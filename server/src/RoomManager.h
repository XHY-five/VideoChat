#pragma once

#include <memory>
#include <string>
#include <unordered_map>
#include <vector>

class UserSession;

// 房间管理器:维护 roomId -> 成员会话列表 的映射。
// 持有 weak_ptr 以避免与会话的 shared_ptr 形成循环引用 ——
// 会话的生命周期由 Beast 异步操作链上的 shared_from_this 保持,
// 断线后引用链断开,weak_ptr 自动失效,惰性清理即可。
//
// 线程模型:io_context 单线程运行,所有回调串行执行,因此无需加锁。
class RoomManager {
public:
    // 加入房间(不存在则创建)。返回空串表示成功,否则为错误原因。
    std::string joinRoom(const std::string& roomId, const std::shared_ptr<UserSession>& session);

    // 离开房间(断线清理时也走这里)
    void leaveRoom(const std::string& roomId, const UserSession* pSession);

    // 向房间内所有成员广播(pExclude 用于排除发送者自己)
    void broadcast(const std::string& roomId, const std::string& text, const UserSession* pExclude);

    // 定向转发给房间内指定 userId(SDP/ICE 信令走这里)。返回是否找到目标。
    bool relayTo(const std::string& roomId, const std::string& targetUserId, const std::string& text);

    // 房间当前有效成员(过滤已失效的 weak_ptr)
    std::vector<std::shared_ptr<UserSession>> members(const std::string& roomId) const;

private:
    std::unordered_map<std::string, std::vector<std::weak_ptr<UserSession>>> m_rooms;
};
