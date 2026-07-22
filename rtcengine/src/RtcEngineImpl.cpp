// rtc_engine.dll 实现:libwebrtc 的完整封装
//
// 结构:
//   EngineImpl                 —— PeerConnectionFactory + 三线程 + 本地音视频轨
//   PeerContext                —— 一条 PeerConnection(对应一个远端用户)+ 观察者
//   VideoSinkBridge            —— 解码帧 I420 -> ARGB 转换后回调给宿主(Qt)
//   CreateSdpObserver/SetSdpObserver —— 异步 SDP 操作的回调桥
#include "RtcApi.h"

#include "CameraCapturer.h"

#include "api/audio_codecs/builtin_audio_decoder_factory.h"
#include "api/audio_codecs/builtin_audio_encoder_factory.h"
#include "api/create_peerconnection_factory.h"
#include "api/jsep.h"
#include "api/make_ref_counted.h"
#include "api/peer_connection_interface.h"
#include "api/rtc_error.h"
#include "api/scoped_refptr.h"
#include "api/video/video_frame.h"
#include "api/video/video_sink_interface.h"
#include "api/video_codecs/video_decoder_factory_template.h"
#include "api/video_codecs/video_decoder_factory_template_libvpx_vp8_adapter.h"
#include "api/video_codecs/video_decoder_factory_template_libvpx_vp9_adapter.h"
#include "api/video_codecs/video_encoder_factory_template.h"
#include "api/video_codecs/video_encoder_factory_template_libvpx_vp8_adapter.h"
#include "api/video_codecs/video_encoder_factory_template_libvpx_vp9_adapter.h"
#include "modules/video_capture/video_capture_factory.h"
#include "rtc_base/thread.h"
#include "third_party/libyuv/include/libyuv/convert_argb.h"

#include <functional>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

namespace {

struct HostCallbacks {
    RtcCandidateCallback onCandidate = nullptr;
    RtcVideoFrameCallback onFrame = nullptr;
    RtcLogCallback onLog = nullptr;
    void* pContext = nullptr;

    void log(const std::string& message) const {
        if (onLog) {
            onLog(pContext, message.c_str());
        }
    }
};

// 视频帧出口:WebRTC 解码线程(或采集线程)送来 VideoFrame,
// 统一转成 ARGB32 后回调宿主。peerId 为空串代表本地预览。
class VideoSinkBridge : public webrtc::VideoSinkInterface<webrtc::VideoFrame> {
public:
    VideoSinkBridge(std::string peerId, const HostCallbacks* pCallbacks)
        : m_peerId(std::move(peerId)), m_pCallbacks(pCallbacks) {}

    void OnFrame(const webrtc::VideoFrame& frame) override {
        if (!m_pCallbacks->onFrame) {
            return;
        }
        // 解码输出可能是硬件/多种 buffer 类型,统一落到 I420(YUV420P)
        const webrtc::scoped_refptr<webrtc::I420BufferInterface> buffer =
            frame.video_frame_buffer()->ToI420();
        if (!buffer) {
            return;
        }
        const int width = buffer->width();
        const int height = buffer->height();
        m_argbBuffer.resize(static_cast<size_t>(width) * height * 4);
        // I420 -> ARGB(字节序 BGRA,恰好对应 QImage::Format_ARGB32 的内存布局)
        libyuv::I420ToARGB(buffer->DataY(), buffer->StrideY(), buffer->DataU(), buffer->StrideU(),
                           buffer->DataV(), buffer->StrideV(), m_argbBuffer.data(), width * 4,
                           width, height);
        m_pCallbacks->onFrame(m_pCallbacks->pContext, m_peerId.c_str(), m_argbBuffer.data(), width,
                              height);
    }

private:
    const std::string m_peerId;
    const HostCallbacks* m_pCallbacks;
    std::vector<uint8_t> m_argbBuffer;  // 复用转换缓冲,OnFrame 单线程串行调用
};

// CreateOffer/CreateAnswer 的异步回调桥
class CreateSdpObserver : public webrtc::CreateSessionDescriptionObserver {
public:
    using Callback = std::function<void(webrtc::SessionDescriptionInterface* pDesc,
                                        const std::string& error)>;
    explicit CreateSdpObserver(Callback callback) : m_callback(std::move(callback)) {}
    void OnSuccess(webrtc::SessionDescriptionInterface* pDesc) override { m_callback(pDesc, {}); }
    void OnFailure(webrtc::RTCError error) override { m_callback(nullptr, error.message()); }

private:
    Callback m_callback;
};

// SetLocal/RemoteDescription 的异步回调桥
class SetSdpObserver : public webrtc::SetSessionDescriptionObserver {
public:
    using Callback = std::function<void(const std::string& error)>;
    explicit SetSdpObserver(Callback callback) : m_callback(std::move(callback)) {}
    void OnSuccess() override { m_callback({}); }
    void OnFailure(webrtc::RTCError error) override { m_callback(error.message()); }

private:
    Callback m_callback;
};

// 一条 PeerConnection = 与一个远端用户的媒体会话(DTLS-SRTP 加密的 RTP/RTCP 通道)
class PeerContext : public webrtc::PeerConnectionObserver {
public:
    PeerContext(std::string peerId, const HostCallbacks* pCallbacks)
        : m_peerId(std::move(peerId)),
          m_pCallbacks(pCallbacks),
          m_videoSink(m_peerId, pCallbacks) {}

    ~PeerContext() override {
        if (m_pc) {
            m_pc->Close();  // 关闭 ICE/DTLS/RTP,停止收发
            m_pc = nullptr;
        }
    }

    void setPeerConnection(webrtc::scoped_refptr<webrtc::PeerConnectionInterface> pc) {
        m_pc = std::move(pc);
    }
    webrtc::PeerConnectionInterface* pc() { return m_pc.get(); }
    const std::string& peerId() const { return m_peerId; }

    // 远端描述已设置后才允许 AddIceCandidate;之前到达的候选先排队
    void setRemoteDescriptionApplied() {
        m_bRemoteDescriptionSet = true;
        for (auto& candidate : m_pendingCandidates) {
            m_pc->AddIceCandidate(candidate.release());
        }
        m_pendingCandidates.clear();
    }

    void addRemoteCandidate(const std::string& sdpMid, int sdpMLineIndex,
                            const std::string& candidate) {
        webrtc::SdpParseError error;
        std::unique_ptr<webrtc::IceCandidateInterface> ice(
            webrtc::CreateIceCandidate(sdpMid, sdpMLineIndex, candidate, &error));
        if (!ice) {
            m_pCallbacks->log("[" + m_peerId + "] bad candidate: " + error.description);
            return;
        }
        // 信令是异步的:候选可能先于 offer/answer 到达,必须缓存,
        // 否则 AddIceCandidate 会因还没有远端描述而失败(常见丢候选 bug)
        if (m_bRemoteDescriptionSet) {
            m_pc->AddIceCandidate(ice.release());
        } else {
            m_pendingCandidates.push_back(std::move(ice));
        }
    }

    // ==== PeerConnectionObserver ====
    // 本端 ICE 收集到一条候选(host/srflx/relay),经宿主->信令服务器转发给对端
    void OnIceCandidate(const webrtc::IceCandidateInterface* pCandidate) override {
        std::string sdp;
        if (!pCandidate->ToString(&sdp)) {
            return;
        }
        if (m_pCallbacks->onCandidate) {
            m_pCallbacks->onCandidate(m_pCallbacks->pContext, m_peerId.c_str(),
                                      pCandidate->sdp_mid().c_str(),
                                      pCandidate->sdp_mline_index(), sdp.c_str());
        }
    }

    // 协商完成后远端轨道到达:把视频轨接到渲染 sink(音频轨自动进默认扬声器)
    void OnTrack(webrtc::scoped_refptr<webrtc::RtpTransceiverInterface> transceiver) override {
        auto track = transceiver->receiver()->track();
        if (track && track->kind() == webrtc::MediaStreamTrackInterface::kVideoKind) {
            static_cast<webrtc::VideoTrackInterface*>(track.get())
                ->AddOrUpdateSink(&m_videoSink, webrtc::VideoSinkWants());
        }
    }

    void OnConnectionChange(
        webrtc::PeerConnectionInterface::PeerConnectionState newState) override {
        m_pCallbacks->log("[" + m_peerId + "] connection state=" +
                          std::string(webrtc::PeerConnectionInterface::AsString(newState)));
    }

    // 其余回调本项目暂不关心
    void OnSignalingChange(webrtc::PeerConnectionInterface::SignalingState) override {}
    void OnDataChannel(webrtc::scoped_refptr<webrtc::DataChannelInterface>) override {}
    void OnIceGatheringChange(webrtc::PeerConnectionInterface::IceGatheringState) override {}

private:
    const std::string m_peerId;
    const HostCallbacks* m_pCallbacks;
    VideoSinkBridge m_videoSink;
    webrtc::scoped_refptr<webrtc::PeerConnectionInterface> m_pc;
    bool m_bRemoteDescriptionSet = false;
    std::vector<std::unique_ptr<webrtc::IceCandidateInterface>> m_pendingCandidates;
};

}  // namespace

// 引擎:工厂 + 三线程模型 + 本地媒体轨 + peerId -> PeerContext 表
struct RtcEngine {
    HostCallbacks callbacks;

    // WebRTC 标准三线程:network(收发包)/worker(编解码等重活)/signaling(API 与回调)
    std::unique_ptr<webrtc::Thread> networkThread;
    std::unique_ptr<webrtc::Thread> workerThread;
    std::unique_ptr<webrtc::Thread> signalingThread;

    webrtc::scoped_refptr<webrtc::PeerConnectionFactoryInterface> factory;
    webrtc::scoped_refptr<CameraCapturer> capturer;
    webrtc::scoped_refptr<webrtc::VideoTrackInterface> videoTrack;
    webrtc::scoped_refptr<webrtc::AudioTrackInterface> audioTrack;
    std::unique_ptr<VideoSinkBridge> localPreviewSink;

    // 解析后的 ICE 服务器(STUN/TURN),每条 PeerConnection 共用
    std::vector<webrtc::PeerConnectionInterface::IceServer> iceServers;

    std::mutex peersMutex;  // Qt 线程与回调线程都会碰 peers 表
    std::map<std::string, std::unique_ptr<PeerContext>> peers;

    PeerContext* findPeer(const std::string& peerId) {
        std::lock_guard<std::mutex> lock(peersMutex);
        const auto it = peers.find(peerId);
        return it == peers.end() ? nullptr : it->second.get();
    }
};

namespace {

constexpr int kCaptureWidth = 640;
constexpr int kCaptureHeight = 480;
constexpr int kCaptureFps = 30;

// CreateOffer/CreateAnswer 共用的后半程:序列化 SDP -> SetLocalDescription -> 回调宿主
void applyLocalDescriptionAndReport(RtcEngine* pEngine, PeerContext* pPeer,
                                    webrtc::SessionDescriptionInterface* pDesc,
                                    const std::string& createError, RtcSdpCallback onSdp,
                                    void* pSdpContext) {
    const std::string peerId = pPeer->peerId();
    if (!pDesc) {
        pEngine->callbacks.log("[" + peerId + "] create sdp failed: " + createError);
        if (onSdp) {
            onSdp(pSdpContext, peerId.c_str(), nullptr);
        }
        return;
    }
    // 先序列化再 SetLocalDescription(后者接管 pDesc 所有权)
    std::string sdp;
    pDesc->ToString(&sdp);
    auto setObserver = webrtc::make_ref_counted<SetSdpObserver>(
        [pEngine, peerId, sdp, onSdp, pSdpContext](const std::string& error) {
            if (!error.empty()) {
                pEngine->callbacks.log("[" + peerId + "] SetLocalDescription failed: " + error);
                if (onSdp) {
                    onSdp(pSdpContext, peerId.c_str(), nullptr);
                }
                return;
            }
            // 本地描述生效,ICE 开始收集候选(OnIceCandidate 随后陆续触发)
            if (onSdp) {
                onSdp(pSdpContext, peerId.c_str(), sdp.c_str());
            }
        });
    pPeer->pc()->SetLocalDescription(setObserver.get(), pDesc);
}

}  // namespace

// 解析 "uri|user|pass;uri2|user2|pass2" 格式的 ICE 服务器串
static std::vector<webrtc::PeerConnectionInterface::IceServer> parseIceServers(
    const char* pIceServers) {
    std::vector<webrtc::PeerConnectionInterface::IceServer> servers;
    if (!pIceServers || !*pIceServers) {
        return servers;
    }
    std::string input{pIceServers};
    size_t start = 0;
    while (start < input.size()) {
        size_t end = input.find(';', start);
        if (end == std::string::npos) {
            end = input.size();
        }
        const std::string entry = input.substr(start, end - start);
        start = end + 1;
        if (entry.empty()) {
            continue;
        }
        const size_t firstBar = entry.find('|');
        const size_t secondBar =
            firstBar == std::string::npos ? std::string::npos : entry.find('|', firstBar + 1);
        webrtc::PeerConnectionInterface::IceServer server;
        server.urls.push_back(entry.substr(0, firstBar));
        if (firstBar != std::string::npos && secondBar != std::string::npos) {
            server.username = entry.substr(firstBar + 1, secondBar - firstBar - 1);
            server.password = entry.substr(secondBar + 1);
        }
        servers.push_back(std::move(server));
    }
    return servers;
}

RTC_API RtcEngine* rtcEngineCreate(RtcCandidateCallback onCandidate, RtcVideoFrameCallback onFrame,
                                   RtcLogCallback onLog, void* pContext,
                                   const char* pIceServers) {
    auto engine = std::make_unique<RtcEngine>();
    engine->callbacks = {onCandidate, onFrame, onLog, pContext};
    engine->iceServers = parseIceServers(pIceServers);

    engine->networkThread = webrtc::Thread::CreateWithSocketServer();
    engine->networkThread->SetName("rtc_network", nullptr);
    engine->networkThread->Start();
    engine->workerThread = webrtc::Thread::Create();
    engine->workerThread->SetName("rtc_worker", nullptr);
    engine->workerThread->Start();
    engine->signalingThread = webrtc::Thread::Create();
    engine->signalingThread->SetName("rtc_signaling", nullptr);
    engine->signalingThread->Start();

    // 编解码器:VP8/VP9(所有 libwebrtc 构建都内置 libvpx,两端一致即可协商成功)。
    // H264/AV1 依赖构建选项,阶段 4 接 Janus 时再按需扩展
    engine->factory = webrtc::CreatePeerConnectionFactory(
        engine->networkThread.get(), engine->workerThread.get(), engine->signalingThread.get(),
        nullptr /* 默认音频设备模块:Windows Core Audio 采集/播放 */,
        webrtc::CreateBuiltinAudioEncoderFactory(), webrtc::CreateBuiltinAudioDecoderFactory(),
        std::make_unique<webrtc::VideoEncoderFactoryTemplate<
            webrtc::LibvpxVp8EncoderTemplateAdapter, webrtc::LibvpxVp9EncoderTemplateAdapter>>(),
        std::make_unique<webrtc::VideoDecoderFactoryTemplate<
            webrtc::LibvpxVp8DecoderTemplateAdapter, webrtc::LibvpxVp9DecoderTemplateAdapter>>(),
        nullptr /* audio mixer */, nullptr /* audio processing */);
    if (!engine->factory) {
        return nullptr;
    }
    return engine.release();
}

RTC_API void rtcEngineDestroy(RtcEngine* pEngine) {
    if (!pEngine) {
        return;
    }
    {
        // 先关所有 PeerConnection,再放轨道/采集,最后停线程 —— 逆依赖顺序析构
        std::lock_guard<std::mutex> lock(pEngine->peersMutex);
        pEngine->peers.clear();
    }
    if (pEngine->videoTrack && pEngine->localPreviewSink) {
        pEngine->videoTrack->RemoveSink(pEngine->localPreviewSink.get());
    }
    pEngine->videoTrack = nullptr;
    pEngine->audioTrack = nullptr;
    pEngine->capturer = nullptr;
    pEngine->factory = nullptr;
    delete pEngine;
}

RTC_API int rtcEnumCameras(char* pNames, int bufferSize) {
    std::unique_ptr<webrtc::VideoCaptureModule::DeviceInfo> deviceInfo(
        webrtc::VideoCaptureFactory::CreateDeviceInfo());
    if (!deviceInfo) {
        return 0;
    }
    const int count = static_cast<int>(deviceInfo->NumberOfDevices());
    std::string joined;
    for (int i = 0; i < count; ++i) {
        char name[256] = {0};
        char uniqueId[256] = {0};
        if (deviceInfo->GetDeviceName(static_cast<uint32_t>(i), name, sizeof(name), uniqueId,
                                      sizeof(uniqueId)) == 0) {
            if (!joined.empty()) {
                joined += '\n';
            }
            joined += name;
        }
    }
    if (pNames && bufferSize > 0) {
        const size_t copyLength = std::min(joined.size(), static_cast<size_t>(bufferSize - 1));
        memcpy(pNames, joined.data(), copyLength);
        pNames[copyLength] = '\0';
    }
    return count;
}

RTC_API int rtcStartLocalMedia(RtcEngine* pEngine, int cameraIndex) {
    if (!pEngine) {
        return -1;
    }
    pEngine->capturer =
        CameraCapturer::create(cameraIndex, kCaptureWidth, kCaptureHeight, kCaptureFps);
    if (!pEngine->capturer) {
        pEngine->callbacks.log("camera open failed (not present or busy)");
        return -2;
    }
    pEngine->videoTrack = pEngine->factory->CreateVideoTrack(pEngine->capturer, "video0");

    // 音频源带默认 3A 处理(回声消除 AEC/噪声抑制 NS/自动增益 AGC)
    auto audioSource = pEngine->factory->CreateAudioSource(webrtc::AudioOptions());
    pEngine->audioTrack = pEngine->factory->CreateAudioTrack("audio0", audioSource.get());

    // 本地预览:直接从视频轨挂一个 sink,不经过编码器(零延迟回显)
    pEngine->localPreviewSink = std::make_unique<VideoSinkBridge>("", &pEngine->callbacks);
    pEngine->videoTrack->AddOrUpdateSink(pEngine->localPreviewSink.get(),
                                         webrtc::VideoSinkWants());
    return 0;
}

RTC_API void rtcSetCameraEnabled(RtcEngine* pEngine, int bEnabled) {
    if (pEngine && pEngine->videoTrack) {
        // disabled 的视频轨会发送黑帧(对端仍收到轨道,只是内容为黑),采集链路保持热备
        pEngine->videoTrack->set_enabled(bEnabled != 0);
    }
}

RTC_API void rtcSetMicEnabled(RtcEngine* pEngine, int bEnabled) {
    if (pEngine && pEngine->audioTrack) {
        pEngine->audioTrack->set_enabled(bEnabled != 0);  // disabled 音频轨发送静音包
    }
}

RTC_API int rtcPeerAdd(RtcEngine* pEngine, const char* pPeerId, int bSendLocalTracks) {
    if (!pEngine || !pPeerId) {
        return -1;
    }
    const std::string peerId{pPeerId};
    {
        // 幂等:已存在则直接复用(重复 Add 会销毁旧连接导致媒体中断)
        std::lock_guard<std::mutex> lock(pEngine->peersMutex);
        if (pEngine->peers.count(peerId)) {
            return 0;
        }
    }
    auto peer = std::make_unique<PeerContext>(peerId, &pEngine->callbacks);

    webrtc::PeerConnectionInterface::RTCConfiguration config;
    config.sdp_semantics = webrtc::SdpSemantics::kUnifiedPlan;
    // ICE 候选优先级:host(直连) > srflx(STUN 打洞) > relay(TURN 中继)。
    // 配了 STUN/TURN 后 ICE 会并行探测所有路径,择优使用,直连不通才走中继
    config.servers = pEngine->iceServers;
    auto result = pEngine->factory->CreatePeerConnectionOrError(
        config, webrtc::PeerConnectionDependencies(peer.get()));
    if (!result.ok()) {
        pEngine->callbacks.log("[" + peerId + "] CreatePeerConnection failed: " +
                               std::string(result.error().message()));
        return -2;
    }
    peer->setPeerConnection(result.MoveValue());

    // 把本地音视频轨加进这条连接(SDP 里各生成一个 m-line,Unified Plan 语义)。
    // SFU 订阅连接不带本地轨:方向由远端 offer 决定(Janus 发 sendonly,我们回 recvonly)
    if (bSendLocalTracks) {
        if (pEngine->audioTrack) {
            peer->pc()->AddTrack(pEngine->audioTrack, {"stream0"});
        }
        if (pEngine->videoTrack) {
            peer->pc()->AddTrack(pEngine->videoTrack, {"stream0"});
        }
    }

    std::lock_guard<std::mutex> lock(pEngine->peersMutex);
    pEngine->peers[peerId] = std::move(peer);
    return 0;
}

RTC_API void rtcPeerRemove(RtcEngine* pEngine, const char* pPeerId) {
    if (!pEngine || !pPeerId) {
        return;
    }
    std::lock_guard<std::mutex> lock(pEngine->peersMutex);
    pEngine->peers.erase(pPeerId);  // 析构时 Close() 释放 ICE/DTLS/RTP 资源
}

RTC_API void rtcPeerCreateOffer(RtcEngine* pEngine, const char* pPeerId, RtcSdpCallback onSdp,
                                void* pSdpContext) {
    PeerContext* pPeer = pEngine ? pEngine->findPeer(pPeerId) : nullptr;
    if (!pPeer) {
        return;
    }
    auto observer = webrtc::make_ref_counted<CreateSdpObserver>(
        [pEngine, pPeer, onSdp, pSdpContext](webrtc::SessionDescriptionInterface* pDesc,
                                             const std::string& error) {
            applyLocalDescriptionAndReport(pEngine, pPeer, pDesc, error, onSdp, pSdpContext);
        });
    pPeer->pc()->CreateOffer(observer.get(),
                             webrtc::PeerConnectionInterface::RTCOfferAnswerOptions());
}

RTC_API void rtcPeerAcceptOffer(RtcEngine* pEngine, const char* pPeerId, const char* pOfferSdp,
                                RtcSdpCallback onSdp, void* pSdpContext) {
    PeerContext* pPeer = pEngine ? pEngine->findPeer(pPeerId) : nullptr;
    if (!pPeer || !pOfferSdp) {
        return;
    }
    webrtc::SdpParseError parseError;
    std::unique_ptr<webrtc::SessionDescriptionInterface> offer =
        webrtc::CreateSessionDescription(webrtc::SdpType::kOffer, pOfferSdp, &parseError);
    if (!offer) {
        pEngine->callbacks.log("bad offer sdp: " + parseError.description);
        return;
    }
    // SetRemoteDescription(offer) 成功后 -> CreateAnswer -> SetLocalDescription(answer)
    auto setObserver = webrtc::make_ref_counted<SetSdpObserver>(
        [pEngine, pPeer, onSdp, pSdpContext](const std::string& error) {
            if (!error.empty()) {
                pEngine->callbacks.log("SetRemoteDescription(offer) failed: " + error);
                return;
            }
            pPeer->setRemoteDescriptionApplied();  // 放行排队中的 ICE 候选
            auto createObserver = webrtc::make_ref_counted<CreateSdpObserver>(
                [pEngine, pPeer, onSdp, pSdpContext](webrtc::SessionDescriptionInterface* pDesc,
                                                     const std::string& createError) {
                    applyLocalDescriptionAndReport(pEngine, pPeer, pDesc, createError, onSdp,
                                                   pSdpContext);
                });
            pPeer->pc()->CreateAnswer(createObserver.get(),
                                      webrtc::PeerConnectionInterface::RTCOfferAnswerOptions());
        });
    pPeer->pc()->SetRemoteDescription(setObserver.get(), offer.release());
}

RTC_API void rtcPeerAcceptAnswer(RtcEngine* pEngine, const char* pPeerId,
                                 const char* pAnswerSdp) {
    PeerContext* pPeer = pEngine ? pEngine->findPeer(pPeerId) : nullptr;
    if (!pPeer || !pAnswerSdp) {
        return;
    }
    webrtc::SdpParseError parseError;
    std::unique_ptr<webrtc::SessionDescriptionInterface> answer =
        webrtc::CreateSessionDescription(webrtc::SdpType::kAnswer, pAnswerSdp, &parseError);
    if (!answer) {
        pEngine->callbacks.log("bad answer sdp: " + parseError.description);
        return;
    }
    auto setObserver =
        webrtc::make_ref_counted<SetSdpObserver>([pEngine, pPeer](const std::string& error) {
            if (!error.empty()) {
                pEngine->callbacks.log("SetRemoteDescription(answer) failed: " + error);
                return;
            }
            // 双方描述齐备,ICE 连通性检查开始;成功后 DTLS 握手 -> SRTP 密钥导出 -> 媒体流动
            pPeer->setRemoteDescriptionApplied();
        });
    pPeer->pc()->SetRemoteDescription(setObserver.get(), answer.release());
}

RTC_API void rtcPeerAddCandidate(RtcEngine* pEngine, const char* pPeerId, const char* pSdpMid,
                                 int sdpMLineIndex, const char* pCandidate) {
    PeerContext* pPeer = pEngine ? pEngine->findPeer(pPeerId) : nullptr;
    if (!pPeer || !pSdpMid || !pCandidate) {
        return;
    }
    pPeer->addRemoteCandidate(pSdpMid, sdpMLineIndex, pCandidate);
}
