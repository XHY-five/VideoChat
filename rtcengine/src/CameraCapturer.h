#pragma once

#include "api/media_stream_interface.h"
#include "media/base/adapted_video_track_source.h"
#include "modules/video_capture/video_capture.h"

// 摄像头采集源:VideoCaptureModule(Windows 上为 DirectShow 实现)抓到原始帧后,
// 经 AdaptedVideoTrackSource 做帧率/分辨率自适应(网络差时编码器会要求降档),
// 再广播给下游所有 sink(各 PeerConnection 的编码器 + 本地预览)。
//
// 数据流:摄像头驱动 -> VCM 采集线程 OnFrame(NV12/YUY2 已转 I420)
//        -> AdaptFrame(可能丢帧/缩放) -> broadcaster -> 编码器/预览
class CameraCapturer : public webrtc::AdaptedVideoTrackSource,
                       public webrtc::VideoSinkInterface<webrtc::VideoFrame> {
public:
    CameraCapturer() = default;  // 仅供 make_ref_counted 使用,外部请走 create()

    // 打开指定序号的摄像头(序号与 rtcEnumCameras 枚举顺序一致)。失败返回 nullptr
    static webrtc::scoped_refptr<CameraCapturer> create(int deviceIndex, int width, int height,
                                                        int maxFps);

    ~CameraCapturer() override;

    // VideoSinkInterface:VCM 采集线程送来的每一帧
    void OnFrame(const webrtc::VideoFrame& frame) override;

    // VideoTrackSourceInterface 必须实现的状态接口
    webrtc::MediaSourceInterface::SourceState state() const override {
        return webrtc::MediaSourceInterface::kLive;
    }
    bool remote() const override { return false; }
    bool is_screencast() const override { return false; }
    std::optional<bool> needs_denoising() const override { return std::nullopt; }

private:
    bool init(int deviceIndex, int width, int height, int maxFps);
    void destroy();

    webrtc::scoped_refptr<webrtc::VideoCaptureModule> m_module;
    webrtc::VideoCaptureCapability m_capability;
};
