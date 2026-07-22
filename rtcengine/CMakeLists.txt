# rtc_engine.dll:libwebrtc 的 CRT 隔离封装层
#
# 关键点:预编译 libwebrtc(shiguredo 构建)使用 /MT 静态 CRT + 无迭代器调试,
# 与 Qt(/MD)不兼容,因此本 DLL 无论 Debug/Release 都固定用 /MT + Release CRT,
# 通过纯 C ABI(include/RtcApi.h)与客户端交互,内存/对象不跨模块边界。

set(WEBRTC_ROOT "E:/cppsoft/webrtc" CACHE PATH "libwebrtc 预编译包根目录(含 include/ lib/)")

if(NOT EXISTS "${WEBRTC_ROOT}/lib/webrtc.lib")
    message(WARNING "未找到 ${WEBRTC_ROOT}/lib/webrtc.lib,跳过 rtc_engine 构建")
    return()
endif()

add_library(rtc_engine SHARED
    include/RtcApi.h
    src/RtcEngineImpl.cpp
    src/CameraCapturer.cpp
)

target_include_directories(rtc_engine
    PUBLIC include
    PRIVATE
        ${WEBRTC_ROOT}/include
        ${WEBRTC_ROOT}/include/third_party/abseil-cpp
        ${WEBRTC_ROOT}/include/third_party/libyuv/include
)

target_compile_definitions(rtc_engine PRIVATE
    RTC_ENGINE_EXPORTS
    WEBRTC_WIN                  # libwebrtc 平台宏
    NOMINMAX WIN32_LEAN_AND_MEAN
    _ITERATOR_DEBUG_LEVEL=0     # 与 Release 版 webrtc.lib 的 STL ABI 保持一致
    NDEBUG                      # 头文件里的 RTC_DCHECK 等与库体一致
    _CRT_SECURE_NO_WARNINGS
)

# 固定 /MT(与 webrtc.lib 一致),Debug 配置也不用 /MTd
set_property(TARGET rtc_engine PROPERTY MSVC_RUNTIME_LIBRARY "MultiThreaded")

# /wd4068:webrtc 头文件里大量 clang 专用杂注,MSVC 下无害
target_compile_options(rtc_engine PRIVATE /utf-8 /bigobj /wd4068)

target_link_libraries(rtc_engine PRIVATE
    ${WEBRTC_ROOT}/lib/webrtc.lib
    # libwebrtc Windows 依赖的系统库:音频(winmm/DMO)、DirectShow 采集(strmiids)、
    # 网络(ws2_32/iphlpapi)、安全(secur32/crypt32)、D3D(屏幕采集/渲染辅助)
    winmm.lib ws2_32.lib iphlpapi.lib secur32.lib crypt32.lib
    dmoguids.lib wmcodecdspuuid.lib msdmo.lib strmiids.lib amstrmid.lib
    d3d11.lib dxgi.lib dwmapi.lib shcore.lib dbghelp.lib
)
