#pragma once

// 信令协议约定(客户端 <-> 信令服务器,WebSocket 文本帧,JSON 编码)
//
// 客户端 -> 服务器:
//   {"type":"join",   "roomId":"1001", "userId":"u1", "nickname":"Alice"}
//   {"type":"leave"}
//   {"type":"offer",     "to":"u2", "sdp":"..."}        // SDP Offer:发起方的媒体能力描述
//   {"type":"answer",    "to":"u1", "sdp":"..."}        // SDP Answer:应答方协商结果
//   {"type":"candidate", "to":"u2", "candidate":"...",  // ICE 候选:可用的网络路径(host/srflx/relay)
//                        "sdpMid":"...", "sdpMLineIndex":0}
//
// 服务器 -> 客户端:
//   {"type":"joined", "roomId":"1001",                  // 加入成功,附带房间现有成员
//                     "members":[{"userId":"u2","nickname":"Bob"}]}
//   {"type":"user-joined", "userId":"u1", "nickname":"Alice"}  // 广播:新成员加入
//   {"type":"user-left",   "userId":"u1"}                      // 广播:成员离开(含断线)
//   {"type":"offer"/"answer"/"candidate", "from":"u1", ...}    // 转发,服务器注入 from 字段
//   {"type":"error", "reason":"..."}
//
// 设计说明:join 时房间不存在则自动创建(create 与 join 合并,简化客户端流程);
// SDP/ICE 服务器只做定向转发,不解析内容 —— 媒体协商完全由两端 PeerConnection 完成。

namespace vc {

// 消息类型常量
inline constexpr const char* kMsgJoin = "join";
inline constexpr const char* kMsgLeave = "leave";
inline constexpr const char* kMsgOffer = "offer";
inline constexpr const char* kMsgAnswer = "answer";
inline constexpr const char* kMsgCandidate = "candidate";
inline constexpr const char* kMsgJoined = "joined";
inline constexpr const char* kMsgUserJoined = "user-joined";
inline constexpr const char* kMsgUserLeft = "user-left";
inline constexpr const char* kMsgError = "error";

}  // namespace vc
