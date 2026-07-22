#include "SignalingServer.h"

#include "UserSession.h"

#include <iostream>

using boost::asio::ip::tcp;

SignalingServer::SignalingServer(boost::asio::io_context& ioContext, unsigned short port)
    : m_ioContext(ioContext), m_acceptor(ioContext, tcp::endpoint(tcp::v4(), port)) {}

void SignalingServer::start() {
    doAccept();
}

void SignalingServer::doAccept() {
    m_acceptor.async_accept([this](boost::system::error_code ec, tcp::socket socket) {
        if (!ec) {
            // 会话由自身异步操作链上的 shared_ptr 保活,这里创建后即可放手
            std::make_shared<UserSession>(std::move(socket), m_roomManager)->start();
        } else {
            std::cerr << "[server] accept failed: " << ec.message() << '\n';
        }
        doAccept();  // 继续接受下一条连接
    });
}
