#pragma once

#include <QImage>
#include <QObject>

#include "RtcApi.h"

// rtc_engine.dll 的 Qt 封装:
// 1. 把 C 回调(WebRTC 内部线程触发)经 QueuedConnection 搬运到 Qt 主线程;
// 2. 把 SignalingClient 的 SDP/ICE 消息接到引擎;
// 3. 视频帧转 QImage 发信号给界面。
//
// 协商规则(避免 offer 冲突/glare):新加入者向房间内每个既有成员发 Offer;
// 既有成员只等待新人的 Offer,绝不主动向新人发起 —— 双向規则天然无碰撞。
class RtcController : public QObject {
    Q_OBJECT
public:
    explicit RtcController(QObject* pParent = nullptr);
    ~RtcController() override;

    // 枚举本机摄像头设备名(可在建引擎前调用,序号即 cameraIndex)
    static QStringList enumerateCameras();

    // 设置 STUN/TURN 服务器(格式 "uri|user|pass;...",在下次 startEngine 时生效)
    void setIceServers(const QString& iceServers) { m_iceServers = iceServers; }

    // ==== Mesh 模式便捷入口 ====
    // 进房后调用:创建引擎、打开摄像头/麦克风,并向每个既有成员发起 Offer
    bool startSession(const QStringList& existingMemberIds, int cameraIndex);
    // 离房/断线时调用:销毁全部 PeerConnection 与采集
    void stopSession();

    // ==== SFU(Janus)模式细粒度接口 ====
    bool startEngine(int cameraIndex);  // 只建引擎+本地采集,不建任何 PeerConnection
    // bPublish=true:发布连接(带本地轨,我方发 offer);false:订阅连接(纯下行,应答对方 offer)
    void addPeer(const QString& peerId, bool bPublish);
    void createOffer(const QString& peerId);
    void removePeer(const QString& userId);

    void setCameraEnabled(bool bEnabled);
    void setMicEnabled(bool bEnabled);

public slots:
    // ==== 接 SignalingClient 的信号 ====
    void onOfferReceived(const QString& from, const QString& sdp);
    void onAnswerReceived(const QString& from, const QString& sdp);
    void onCandidateReceived(const QString& from, const QString& candidate, const QString& sdpMid,
                             int sdpMLineIndex);
    void onUserLeft(const QString& userId);

signals:
    // ==== 发往 SignalingClient ====
    void offerReady(const QString& to, const QString& sdp);
    void answerReady(const QString& to, const QString& sdp);
    void candidateReady(const QString& to, const QString& candidate, const QString& sdpMid,
                        int sdpMLineIndex);
    // ==== 发往界面 ====
    void localFrameReady(const QImage& frame);
    void remoteFrameReady(const QString& userId, const QImage& frame);
    void rtcError(const QString& message);

private:
    // C 回调蹦床:pContext == this,内部用 QMetaObject::invokeMethod 切回主线程
    static void onCandidateTrampoline(void* pContext, const char* pPeerId, const char* pSdpMid,
                                      int sdpMLineIndex, const char* pCandidate);
    static void onFrameTrampoline(void* pContext, const char* pPeerId, const uint8_t* pArgb,
                                  int width, int height);
    static void onLogTrampoline(void* pContext, const char* pMessage);
    // CreateOffer 结果回调(pSdpContext 为堆上的 SdpContext,用完即删)
    static void onOfferSdpTrampoline(void* pSdpContext, const char* pPeerId, const char* pSdp);
    static void onAnswerSdpTrampoline(void* pSdpContext, const char* pPeerId, const char* pSdp);

    RtcEngine* m_pEngine = nullptr;
    QString m_iceServers;
};
