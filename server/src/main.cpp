// 信令服务器入口:用法 signaling_server [port],默认 9000
#include "SignalingServer.h"

#include <boost/asio/signal_set.hpp>

#include <iostream>

namespace {
constexpr unsigned short kDefaultPort = 9000;
}

int main(int argc, char* argv[]) {
    const unsigned short port =
        (argc > 1) ? static_cast<unsigned short>(std::stoi(argv[1])) : kDefaultPort;
    try {
        // 单线程 io_context:所有会话与房间操作都在同一线程串行执行,
        // 信令消息量小(每秒几十条),单线程足够且天然免锁
        boost::asio::io_context ioContext{1};

        SignalingServer server{ioContext, port};
        server.start();

        // Ctrl+C 优雅退出
        boost::asio::signal_set signals{ioContext, SIGINT, SIGTERM};
        signals.async_wait([&ioContext](auto, auto) { ioContext.stop(); });

        std::cout << "[server] signaling server listening on 0.0.0.0:" << port << '\n';
        ioContext.run();
        std::cout << "[server] stopped\n";
    } catch (const std::exception& e) {
        std::cerr << "[server] fatal: " << e.what() << '\n';
        return 1;
    }
    return 0;
}
