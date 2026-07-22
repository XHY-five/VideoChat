#include "CameraCapturer.h"

#include "api/make_ref_counted.h"
#include "modules/video_capture/video_capture_factory.h"

webrtc::scoped_refptr<CameraCapturer> CameraCapturer::create(int deviceIndex, int width,
                                                             int height, int maxFps) {
    auto capturer = webrtc::make_ref_counted<CameraCapturer>();
    if (!capturer->init(deviceIndex, width, height, maxFps)) {
        return nullptr;
    }
    return capturer;
}

bool CameraCapturer::init(int deviceIndex, int width, int height, int maxFps) {
    std::unique_ptr<webrtc::VideoCaptureModule::DeviceInfo> deviceInfo(
        webrtc::VideoCaptureFactory::CreateDeviceInfo());
    if (!deviceInfo || deviceIndex < 0 ||
        static_cast<uint32_t>(deviceIndex) >= deviceInfo->NumberOfDevices()) {
        return false;
    }
    char name[256] = {0};
    char uniqueId[256] = {0};
    if (deviceInfo->GetDeviceName(static_cast<uint32_t>(deviceIndex), name, sizeof(name), uniqueId,
                                  sizeof(uniqueId)) != 0) {
        return false;
    }

    m_module = webrtc::VideoCaptureFactory::Create(uniqueId);
    if (!m_module) {
        return false;
    }
    // 注册帧回调后启动采集。VCM 内部会把 YUY2/NV12/MJPEG 等相机原生格式转成 I420
    m_module->RegisterCaptureDataCallback(this);

    webrtc::VideoCaptureCapability requested;
    requested.width = width;
    requested.height = height;
    requested.maxFPS = maxFps;
    requested.videoType = webrtc::VideoType::kI420;
    // 相机不一定支持请求的参数,让驱动挑一个最接近的能力档位
    if (deviceInfo->GetBestMatchedCapability(uniqueId, requested, m_capability) < 0) {
        m_capability = requested;
    }
    if (m_module->StartCapture(m_capability) != 0) {
        destroy();
        return false;
    }
    return m_module->CaptureStarted();
}

void CameraCapturer::OnFrame(const webrtc::VideoFrame& frame) {
    // 交给基类:先按下游要求做自适应(丢帧/降分辨率),再分发给所有 sink。
    // 弱网时编码器通过 VideoSinkWants 反压到这里,是 WebRTC 拥塞控制闭环的一环
    AdaptedVideoTrackSource::OnFrame(frame);
}

void CameraCapturer::destroy() {
    if (m_module) {
        m_module->StopCapture();
        m_module->DeRegisterCaptureDataCallback();
        m_module = nullptr;
    }
}

CameraCapturer::~CameraCapturer() {
    destroy();
}
