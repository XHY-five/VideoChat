#include "UserSession.h"

#include "Message.h"
#include "RoomManager.h"

#include <boost/json.hpp>

#include <iostream>

namespace beast = boost::beast;
namespace websocket = boost::beast::websocket;
namespace json = boost::json;

UserSession::UserSession(boost::asio::ip::tcp::socket&& socket, RoomManager& roomManager)
    : m_ws(std::move(socket)), m_roomManager(roomManager) {}

void UserSession::start() {
    // 接受 WebSocket 升级握手(HTTP Upgrade -> WebSocket)
    m_ws.async_accept(beast::bind_front_handler(&UserSession::onAccept, shared_from_this()));
}

void UserSession::onAccept(beast::error_code ec) {
    if (ec) {
        std::cerr << "[session] handshake failed: " << ec.message() << '\n';
        return;  // 不再发起异步操作,会话自动析构
    }
    doRead();
}

void UserSession::doRead() {
    m_ws.async_read(m_readBuffer, beast::bind_front_handler(&UserSession::onRead, shared_from_this()));
}

void UserSession::onRead(beast::error_code ec, std::size_t /*bytesRead*/) {
    if (ec) {
        // 对端正常关闭或异常断线(拔网线/崩溃)都会走到这里,统一做房间清理
        cleanupOnClose();
        return;
    }
    const std::string text = beast::buffers_to_string(m_readBuffer.data());
    m_readBuffer.consume(m_readBuffer.size());
    handleMessage(text);
    doRead();  // 继续读循环
}

void UserSession::send(std::string text) {
    m_writeQueue.push_back(std::move(text));
    // 队列原本为空说明当前没有进行中的 async_write,需要启动发送;
    // 否则 onWrite 完成后会自动发送下一条
    if (m_writeQueue.size() == 1) {
        m_ws.text(true);
        m_ws.async_write(boost::asio::buffer(m_writeQueue.front()),
                         beast::bind_front_handler(&UserSession::onWrite, shared_from_this()));
    }
}

void UserSession::onWrite(beast::error_code ec, std::size_t /*bytesWritten*/) {
    if (ec) {
        cleanupOnClose();
        return;
    }
    m_writeQueue.pop_front();
    if (!m_writeQueue.empty()) {
        m_ws.text(true);
        m_ws.async_write(boost::asio::buffer(m_writeQueue.front()),
                         beast::bind_front_handler(&UserSession::onWrite, shared_from_this()));
    }
}

void UserSession::handleMessage(const std::string& text) {
    json::object msg;
    try {
        msg = json::parse(text).as_object();
    } catch (const std::exception&) {
        sendError("invalid json");
        return;
    }

    const auto* pType = msg.if_contains("type");
    if (!pType || !pType->is_string()) {
        sendError("missing type");
        return;
    }
    const std::string type{pType->as_string()};

    if (type == vc::kMsgJoin) {
        handleJoin(msg);
    } else if (type == vc::kMsgLeave) {
        handleLeave();
    } else if (type == vc::kMsgOffer || type == vc::kMsgAnswer || type == vc::kMsgCandidate) {
        handleRelay(std::move(msg));
    } else {
        sendError("unknown type: " + type);
    }
}

void UserSession::handleJoin(const json::object& msg) {
    if (!m_roomId.empty()) {
        sendError("already in room");
        return;
    }
    const auto* pRoomId = msg.if_contains("roomId");
    const auto* pUserId = msg.if_contains("userId");
    if (!pRoomId || !pRoomId->is_string() || pRoomId->as_string().empty() ||
        !pUserId || !pUserId->is_string() || pUserId->as_string().empty()) {
        sendError("join requires roomId and userId");
        return;
    }
    m_userId = std::string{pUserId->as_string()};
    if (const auto* pNickname = msg.if_contains("nickname"); pNickname && pNickname->is_string()) {
        m_nickname = std::string{pNickname->as_string()};
    }
    const std::string roomId{pRoomId->as_string()};

    if (const std::string reason = m_roomManager.joinRoom(roomId, shared_from_this()); !reason.empty()) {
        m_userId.clear();
        sendError(reason);
        return;
    }
    m_roomId = roomId;

    // 回执 joined:附带房间现有成员,客户端据此对每个老成员各建一条 PeerConnection
    json::array memberArray;
    for (const auto& member : m_roomManager.members(m_roomId)) {
        if (member.get() != this) {
            memberArray.push_back({{"userId", member->userId()}, {"nickname", member->nickname()}});
        }
    }
    send(json::serialize(json::object{
        {"type", vc::kMsgJoined}, {"roomId", m_roomId}, {"members", std::move(memberArray)}}));

    // 广播 user-joined:通知老成员有新人加入(排除自己)
    m_roomManager.broadcast(m_roomId,
                            json::serialize(json::object{{"type", vc::kMsgUserJoined},
                                                         {"userId", m_userId},
                                                         {"nickname", m_nickname}}),
                            this);
    std::cout << "[room " << m_roomId << "] " << m_userId << " joined\n";
}

void UserSession::handleLeave() {
    if (m_roomId.empty()) {
        sendError("not in room");
        return;
    }
    cleanupOnClose();  // 主动离开与断线走同一条清理路径
}

void UserSession::handleRelay(json::object msg) {
    if (m_roomId.empty()) {
        sendError("not in room");
        return;
    }
    const auto* pTo = msg.if_contains("to");
    if (!pTo || !pTo->is_string()) {
        sendError("relay requires 'to'");
        return;
    }
    const std::string targetUserId{pTo->as_string()};
    // 注入 from 字段后原样转发 —— 服务器不解析 SDP/candidate 内容,
    // 媒体协商(编解码、ICE 路径选择)完全由两端 PeerConnection 自行完成
    msg["from"] = m_userId;
    if (!m_roomManager.relayTo(m_roomId, targetUserId, json::serialize(msg))) {
        sendError("target user not found: " + targetUserId);
    }
}

void UserSession::sendError(const std::string& reason) {
    send(json::serialize(json::object{{"type", vc::kMsgError}, {"reason", reason}}));
}

void UserSession::cleanupOnClose() {
    if (m_roomId.empty()) {
        return;
    }
    const std::string roomId = std::exchange(m_roomId, {});
    // 先移除自己再广播,避免消息发回给已关闭的连接
    m_roomManager.leaveRoom(roomId, this);
    m_roomManager.broadcast(
        roomId, json::serialize(json::object{{"type", vc::kMsgUserLeft}, {"userId", m_userId}}), this);
    std::cout << "[room " << roomId << "] " << m_userId << " left\n";
}
