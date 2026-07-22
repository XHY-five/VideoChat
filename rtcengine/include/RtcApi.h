#pragma once

// rtc_engine.dll 对外接口(纯 C ABI)
//
// 为什么要这层 DLL:预编译 libwebrtc 静态库使用 /MT(静态 CRT),
// 而 Qt 官方二进制使用 /MD(动态 CRT),两者无法链接进同一模块。
// 解决方案:libwebrtc 封装进本 DLL(/MT),Qt 客户端(/MD)只通过纯 C 接口交互。
// 边界纪律:不跨边界传递 C++ 对象/STL/所有权;字符串在回调期间有效,接收方须立即拷贝。
//
// 线程模型:所有回调都在 WebRTC 内部线程(信令线程/采集线程/解码线程)触发,
// 调用方(Qt)必须自行切回 UI 线程,禁止在回调里直接操作界面或长时间阻塞。

#include <stdint.h>

#ifdef RTC_ENGINE_EXPORTS
#define RTC_API extern "C" __declspec(dllexport)
#else
#define RTC_API extern "C" __declspec(dllimport)
#endif

typedef struct RtcEngine RtcEngine;  // 不透明句柄

// ICE 候选就绪(本端收集到一条可用网络路径:host/srflx/relay),需经信令转发给对端
typedef void (*RtcCandidateCallback)(void* pContext, const char* pPeerId, const char* pSdpMid,
                                     int sdpMLineIndex, const char* pCandidate);
// 解码后的视频帧,ARGB32 格式(每像素4字节,行连续)。pPeerId 为空串表示本地摄像头预览
typedef void (*RtcVideoFrameCallback)(void* pContext, const char* pPeerId, const uint8_t* pArgb,
                                      int width, int height);
// SDP 生成结果(CreateOffer/CreateAnswer 完成);pSdp 为 NULL 表示失败
typedef void (*RtcSdpCallback)(void* pContext, const char* pPeerId, const char* pSdp);
// 引擎内部日志(调试用)
typedef void (*RtcLogCallback)(void* pContext, const char* pMessage);

// ==== 引擎生命周期 ====
// pIceServers:ICE 服务器列表,格式 "uri|user|pass;uri2|user2|pass2"。
//   STUN 无需凭证(如 "stun:1.2.3.4:3478||"),TURN 必须带用户名密码。
//   传 NULL 或空串 = 不配 ICE 服务器,只用 host 候选(仅局域网可通)。
RTC_API RtcEngine* rtcEngineCreate(RtcCandidateCallback onCandidate, RtcVideoFrameCallback onFrame,
                                   RtcLogCallback onLog, void* pContext,
                                   const char* pIceServers);
RTC_API void rtcEngineDestroy(RtcEngine* pEngine);

// 枚举摄像头设备(可在创建引擎前调用)。设备名写入 pNames,每个设备一行以 '\n' 分隔;
// 返回设备总数。同一物理摄像头同时只能被一个进程独占(DirectShow 限制)
RTC_API int rtcEnumCameras(char* pNames, int bufferSize);

// 打开指定摄像头+麦克风并创建本地音视频轨。返回 0 成功,非 0 失败(设备不存在/被占用)
RTC_API int rtcStartLocalMedia(RtcEngine* pEngine, int cameraIndex);
// 开关摄像头/麦克风:track 置为 disabled 后编码器发送黑帧/静音,不销毁采集链路
RTC_API void rtcSetCameraEnabled(RtcEngine* pEngine, int bEnabled);
RTC_API void rtcSetMicEnabled(RtcEngine* pEngine, int bEnabled);

// ==== PeerConnection 管理 ====
// Mesh 模式:每个远端用户一条双向连接(bSendLocalTracks=1)。
// SFU 模式(Janus):发布连接 bSendLocalTracks=1(只上行);
//                 订阅连接 bSendLocalTracks=0(只下行,Janus 发 offer 我们应答)。
RTC_API int rtcPeerAdd(RtcEngine* pEngine, const char* pPeerId, int bSendLocalTracks);
RTC_API void rtcPeerRemove(RtcEngine* pEngine, const char* pPeerId);

// 发起方:CreateOffer -> SetLocalDescription -> onSdp 回调(拿到后经信令发给对端)
RTC_API void rtcPeerCreateOffer(RtcEngine* pEngine, const char* pPeerId,
                                RtcSdpCallback onSdp, void* pSdpContext);
// 应答方:SetRemoteDescription(offer) -> CreateAnswer -> SetLocalDescription -> onSdp 回调
RTC_API void rtcPeerAcceptOffer(RtcEngine* pEngine, const char* pPeerId, const char* pOfferSdp,
                                RtcSdpCallback onSdp, void* pSdpContext);
// 发起方收到对端 answer
RTC_API void rtcPeerAcceptAnswer(RtcEngine* pEngine, const char* pPeerId, const char* pAnswerSdp);
// 收到对端经信令转发来的 ICE 候选
RTC_API void rtcPeerAddCandidate(RtcEngine* pEngine, const char* pPeerId, const char* pSdpMid,
                                 int sdpMLineIndex, const char* pCandidate);
