#pragma once

#include <QHash>
#include <QJsonObject>
#include <QObject>
#include <QTimer>
#include <QUrl>
#include <QWebSocket>

#include <functional>

// Janus VideoRoom 客户端(SFU 模式的信令层)。
//
// 协议要点(WebSocket 子协议必须是 "janus-protocol"):
//   1. create session -> 得 session_id,之后每 25s 发 keepalive(超时 60s 会话销毁);
//   2. attach 到 janus.plugin.videoroom -> 得 handle_id(一个 handle = 一条 PeerConnection);
//   3. 发布:publisher handle 上 join(ptype=publisher) -> publish(带本地 offer)
//      -> Janus 回 answer,我上行一路流到 SFU;
//   4. 订阅:对房间里每个 publisher 各 attach 一个 subscriber handle,
//      join(ptype=subscriber, feed=对方id) -> Janus 主动发 offer(sendonly)
//      -> 我们回 answer(start 请求) -> Janus 把该 publisher 的 RTP 转发给我;
//   5. trickle:双向 ICE 候选都经 handle 转发。
//
// 与 Mesh 的本质区别:我只有 1 路上行(发给 Janus),下行 N-1 路由 Janus 转发,
// 上行带宽 O(1);Mesh 是每个对端各编码发一份,上行 O(N)。
//
// peer 标签约定(对接 RtcController):发布连接 = "pub",订阅连接 = feedId 十进制字符串。
class JanusClient : public QObject {
    Q_OBJECT
public:
    explicit JanusClient(QObject* pParent = nullptr);

    // 连接 Janus 并加入(必要时先创建)房间。display 为对外昵称
    void connectAndJoin(const QUrl& serverUrl, qint64 roomId, const QString& display);
    void leave();

    // 本地 publish offer 就绪(RtcController 生成) -> 发给 Janus
    void sendPublishOffer(const QString& sdp);
    // 订阅 answer 就绪 -> start 请求
    void sendSubscribeAnswer(qint64 feedId, const QString& sdp);
    // 本地 ICE 候选 -> 对应 handle 的 trickle
    void sendTrickle(const QString& peerTag, const QString& sdpMid, int sdpMLineIndex,
                     const QString& candidate);

    qint64 selfFeedId() const { return m_selfFeedId; }

signals:
    void joined(qint64 selfFeedId);                              // 已作为 publisher 入房
    void publisherAdded(qint64 feedId, const QString& display);  // 房间里出现新的发布者
    void publisherRemoved(qint64 feedId);
    void publishAnswerReady(const QString& sdp);                 // Janus 对 publish offer 的应答
    void subscribeOfferReady(qint64 feedId, const QString& sdp); // Janus 的订阅 offer
    void remoteCandidate(const QString& peerTag, const QString& sdpMid, int sdpMLineIndex,
                         const QString& candidate);
    void serverError(const QString& reason);
    void connectionLost(const QString& reason);

private slots:
    void onConnected();
    void onDisconnected();
    void onTextMessage(const QString& text);

private:
    using ResponseHandler = std::function<void(const QJsonObject&)>;

    // 发送 janus 请求;withSession/handleId 控制路由字段;handler 处理 success/error 应答
    void sendJanus(const QString& type, const QJsonObject& extra, qint64 handleId,
                   ResponseHandler handler);
    // 在指定 handle 上发 videoroom 插件消息(body + 可选 jsep)
    void sendPluginMessage(qint64 handleId, const QJsonObject& body, const QJsonObject& jsep,
                           ResponseHandler handler);
    void createRoomThenJoin();
    void joinAsPublisher();
    void subscribeToFeed(qint64 feedId, const QString& display);
    void handlePluginEvent(qint64 senderHandle, const QJsonObject& data, const QJsonObject& jsep);
    void resetState();

    QWebSocket m_webSocket;
    QTimer m_keepaliveTimer;   // 25s 心跳,防会话超时回收
    QUrl m_serverUrl;
    qint64 m_roomId = 0;
    QString m_display;

    qint64 m_sessionId = 0;
    qint64 m_publisherHandle = 0;
    qint64 m_privateId = 0;    // 订阅时关联发布身份,房间事件才会推给我们
    qint64 m_selfFeedId = 0;   // 自己的 publisher id(客户端自选,避开 uint64 精度问题)

    QHash<qint64, qint64> m_feedToHandle;    // feedId -> subscriber handleId
    QHash<qint64, qint64> m_handleToFeed;    // 反向表:事件按 sender handle 路由
    QHash<QString, ResponseHandler> m_pendingTransactions;
    bool m_bLeaving = false;
    quint32 m_transactionSeq = 0;
};
