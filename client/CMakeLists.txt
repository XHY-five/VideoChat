# Qt6 客户端构建配置
# 依赖:Qt6 Widgets(界面) + WebSockets(信令)
find_package(Qt6 COMPONENTS Widgets WebSockets)

if(NOT Qt6_FOUND)
    message(WARNING "Qt6 未找到,跳过客户端构建。请通过 -DCMAKE_PREFIX_PATH=<Qt安装目录> 指定,例如 D:/Qt/6.9.3/msvc2022_64")
    return()
endif()

qt_standard_project_setup()  # 开启 AUTOMOC 等 Qt 构建约定

qt_add_executable(videochat_client
    src/main.cpp
    src/signaling/SignalingClient.h
    src/signaling/SignalingClient.cpp
    src/signaling/JanusClient.h
    src/signaling/JanusClient.cpp
    src/rtc/RtcController.h
    src/rtc/RtcController.cpp
    src/ui/LoginWidget.h
    src/ui/LoginWidget.cpp
    src/ui/VideoTileWidget.h
    src/ui/VideoTileWidget.cpp
    src/ui/RoomWidget.h
    src/ui/RoomWidget.cpp
    src/ui/MainWindow.h
    src/ui/MainWindow.cpp
)

target_include_directories(videochat_client PRIVATE src)
target_link_libraries(videochat_client PRIVATE Qt6::Widgets Qt6::WebSockets)

# WebRTC 引擎(CRT 隔离 DLL,见 rtcengine/CMakeLists.txt)
if(TARGET rtc_engine)
    target_link_libraries(videochat_client PRIVATE rtc_engine)
    # 把 rtc_engine.dll 拷到 exe 旁边
    add_custom_command(TARGET videochat_client POST_BUILD
        COMMAND ${CMAKE_COMMAND} -E copy_if_different
                $<TARGET_FILE:rtc_engine> $<TARGET_FILE_DIR:videochat_client>
        COMMENT "copy rtc_engine.dll")
else()
    message(WARNING "rtc_engine 未构建,客户端将只有信令功能(阶段 2 形态)")
    target_compile_definitions(videochat_client PRIVATE VIDEOCHAT_NO_RTC)
endif()

if(MSVC)
    target_compile_options(videochat_client PRIVATE /utf-8)
endif()

# 构建后自动拷贝 Qt 运行时 DLL,使 exe 可直接运行
if(TARGET Qt6::windeployqt)
    add_custom_command(TARGET videochat_client POST_BUILD
        COMMAND Qt6::windeployqt --no-translations $<TARGET_FILE:videochat_client>
        COMMENT "windeployqt: 部署 Qt 运行时")
endif()
