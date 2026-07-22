#pragma once

#include "RoomManager.h"

#include <boost/asio/ip/tcp.hpp>

// 信令服务器:监听 TCP 端口,每接受一条连接就创建一个 UserSession。
// 会话完成 WebSocket 握手后自行进入读循环,服务器本身不保存会话列表 ——
// 会话归属关系全部由 RoomManager 管理。
class SignalingServer {
public:
    SignalingServer(boost::asio::io_context& ioContext, unsigned short port);

    void start();

private:
    void doAccept();

    boost::asio::io_context& m_ioContext;
    boost::asio::ip::tcp::acceptor m_acceptor;
    RoomManager m_roomManager;
};
