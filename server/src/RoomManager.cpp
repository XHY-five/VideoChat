#include "RoomManager.h"

#include "UserSession.h"

#include <algorithm>

std::vector<std::shared_ptr<UserSession>> RoomManager::members(const std::string& roomId) const {
    std::vector<std::shared_ptr<UserSession>> result;
    const auto it = m_rooms.find(roomId);
    if (it == m_rooms.end()) {
        return result;
    }
    for (const auto& weakSession : it->second) {
        if (auto session = weakSession.lock()) {
            result.push_back(std::move(session));
        }
    }
    return result;
}

std::string RoomManager::joinRoom(const std::string& roomId, const std::shared_ptr<UserSession>& session) {
    // 同一房间内 userId 必须唯一 —— 后续 SDP/ICE 定向转发靠 userId 寻址
    for (const auto& member : members(roomId)) {
        if (member->userId() == session->userId()) {
            return "userId already exists in room";
        }
    }
    m_rooms[roomId].push_back(session);
    return {};
}

void RoomManager::leaveRoom(const std::string& roomId, const UserSession* pSession) {
    const auto it = m_rooms.find(roomId);
    if (it == m_rooms.end()) {
        return;
    }
    // 顺带清理已断线失效的 weak_ptr
    auto& sessions = it->second;
    std::erase_if(sessions, [pSession](const std::weak_ptr<UserSession>& weakSession) {
        const auto session = weakSession.lock();
        return !session || session.get() == pSession;
    });
    // 空房间即销毁,房间生命周期完全由成员数决定
    if (sessions.empty()) {
        m_rooms.erase(it);
    }
}

void RoomManager::broadcast(const std::string& roomId, const std::string& text, const UserSession* pExclude) {
    for (const auto& member : members(roomId)) {
        if (member.get() != pExclude) {
            member->send(text);
        }
    }
}

bool RoomManager::relayTo(const std::string& roomId, const std::string& targetUserId, const std::string& text) {
    for (const auto& member : members(roomId)) {
        if (member->userId() == targetUserId) {
            member->send(text);
            return true;
        }
    }
    return false;
}
