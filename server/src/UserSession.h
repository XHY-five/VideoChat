#pragma once

#include <boost/beast/core.hpp>
#include <boost/beast/websocket.hpp>
#include <boost/json/fwd.hpp>

#include <deque>
#include <memory>
#include <string>

class RoomManager;

// 一条 WebSocket 连接 = 一个用户会话。
// 职责:WebSocket 握手、异步收发 JSON 信令、按 type 分发处理、断线时从房间清理。
//
// 生命周期:由挂在异步操作链上的 shared_from_this 保持;
// 读循环出错(对端关闭/断网)后不再发起新的异步操作,引用计数归零自动析构。
class UserSession : public std::enable_shared_from_this<UserSession> {
public:
    UserSession(boost::asio::ip::tcp::socket&& socket, RoomManager& roomManager);

    // 发起 WebSocket 握手,成功后进入读循环
    void start();

    // 排队发送一条文本消息(仅在 io_context 线程调用,单线程模型下无需加锁)
    void send(std::string text);

    const std::string& userId() const { return m_userId; }
    const std::string& nickname() const { return m_nickname; }

private:
    void onAccept(boost::beast::error_code ec);
    void doRead();
    void onRead(boost::beast::error_code ec, std::size_t bytesRead);
    void onWrite(boost::beast::error_code ec, std::size_t bytesWritten);

    // 协议分发
    void handleMessage(const std::string& text);
    void handleJoin(const boost::json::object& msg);
    void handleLeave();
    // offer/answer/candidate 统一走定向转发:注入 from 后原样转给 to 指定的成员
    void handleRelay(boost::json::object msg);
    void sendError(const std::string& reason);

    // 断线/关闭时的房间清理:广播 user-left 并从房间移除
    void cleanupOnClose();

    boost::beast::websocket::stream<boost::beast::tcp_stream> m_ws;
    boost::beast::flat_buffer m_readBuffer;
    // 发送队列:Beast 要求同一时刻至多一个未完成的 async_write,
    // 广播场景下多条消息可能同时到达,必须排队逐条发送
    std::deque<std::string> m_writeQueue;
    RoomManager& m_roomManager;
    std::string m_userId;
    std::string m_nickname;
    std::string m_roomId;  // 为空表示尚未加入任何房间
};
