#pragma once

#include <QObject>
#include <QUrl>
#include <QWebSocket>

// 房间成员信息(信令层视角:只有身份标识,媒体流在阶段 3 由 PeerConnection 关联)
struct RoomMember {
    QString userId;
    QString nickname;
};

// 信令客户端:封装与信令服务器之间的 WebSocket + JSON 协议。
// 协议约定与服务器端 server/src/Message.h 完全对应。
//
// 职责边界:只负责信令(身份、房间关系、SDP/ICE 文本转发),
// 不接触任何媒体数据 —— 音视频走 WebRTC 的 RTP/SRTP 通道,与本类无关。
class SignalingClient : public QObject {
    Q_OBJECT
public:
    explicit SignalingClient(QObject* pParent = nullptr);

    // 连接服务器,连接建立后自动发送 join(两步合一,简化 UI 层状态管理)
    void connectAndJoin(const QUrl& serverUrl, const QString& roomId,
                        const QString& userId, const QString& nickname);

    // 主动离开房间并断开连接
    void leave();

    // ==== SDP/ICE 定向转发(阶段 3 的 PeerConnection 协商走这里) ====
    // Offer:发起方描述自己的媒体能力(编解码、传输参数)
    void sendOffer(const QString& to, const QString& sdp);
    // Answer:应答方给出协商结果
    void sendAnswer(const QString& to, const QString& sdp);
    // Candidate:ICE 收集到的候选网络路径(host/srflx/relay)
    void sendCandidate(const QString& to, const QString& candidate,
                       const QString& sdpMid, int sdpMLineIndex);

    const QString& userId() const { return m_userId; }
    const QString& nickname() const { return m_nickname; }
    bool bIsInRoom() const { return m_bInRoom; }

signals:
    // 加入成功:members 为房间内已有成员,阶段 3 起客户端对每个成员各建一条 PeerConnection
    void joined(const QString& roomId, const QList<RoomMember>& members);
    void userJoined(const RoomMember& member);
    void userLeft(const QString& userId);
    void offerReceived(const QString& from, const QString& sdp);
    void answerReceived(const QString& from, const QString& sdp);
    void candidateReceived(const QString& from, const QString& candidate,
                           const QString& sdpMid, int sdpMLineIndex);
    void serverError(const QString& reason);   // 服务器返回的协议级错误(如 userId 重复)
    void connectionLost(const QString& reason); // 连接层断开(网络异常/服务器关闭)

private slots:
    void onConnected();
    void onDisconnected();
    void onSocketError(QAbstractSocket::SocketError error);
    void onTextMessage(const QString& text);

private:
    void sendJson(const QJsonObject& msg);

    QWebSocket m_webSocket;
    QString m_roomId;
    QString m_userId;
    QString m_nickname;
    bool m_bInRoom = false;
    bool m_bLeaving = false;  // 主动离开时不把 disconnected 当作异常上报
};
