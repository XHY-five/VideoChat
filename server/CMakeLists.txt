# 信令服务器构建配置
# 依赖:Boost.Beast(WebSocket,header-only) + Boost.JSON(编译库)
find_package(Boost CONFIG REQUIRED COMPONENTS json headers)

add_executable(signaling_server
    src/main.cpp
    src/SignalingServer.cpp
    src/UserSession.cpp
    src/RoomManager.cpp
)

add_executable(signaling_test_client
    tests/SignalingTestClient.cpp
)

foreach(target signaling_server signaling_test_client)
    target_link_libraries(${target} PRIVATE Boost::json Boost::headers)
    if(WIN32)
        # Asio 在 Windows 上需要指定最低系统版本,并链接 Winsock
        target_compile_definitions(${target} PRIVATE _WIN32_WINNT=0x0A00)
        target_link_libraries(${target} PRIVATE ws2_32 mswsock)
    endif()
    if(MINGW)
        # Beast/JSON 模板实例化多,Debug 下目标文件段数超默认上限,需开启 big-obj
        target_compile_options(${target} PRIVATE -Wa,-mbig-obj)
    endif()
    if(MSVC)
        # /utf-8:源码含 UTF-8 中文注释;/bigobj:Beast 模板展开后段数超限
        target_compile_options(${target} PRIVATE /utf-8 /bigobj)
    endif()
endforeach()
