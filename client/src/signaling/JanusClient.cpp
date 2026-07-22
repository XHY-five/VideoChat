#include "JanusClient.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QRandomGenerator>
#include <QWebSocketHandshakeOptions>

namespace {
constexpr int kKeepaliveIntervalMs = 25 * 1000;  // Janus 会话 60s 无心跳即销毁
const QString kVideoRoomPlugin = QStringLiteral("janus.plugin.videoroom");
}  // namespace

JanusClient::JanusClient(QObject* pParent) : QObject(pParent) {
    connect(&m_webSocket, &QWebSocket::connected, this, &JanusClient::onConnected);
    connect(&m_webSocket, &QWebSocket::disconnected, this, &JanusClient::onDisconnected);
    connect(&m_webSocket, &QWebSocket::textMessageReceived, this, &JanusClient::onTextMessage);
    connect(&m_webSocket, &QWebSocket::errorOccurred, this, [this](QAbstractSocket::SocketError) {
        if (!m_bLeaving && m_sessionId == 0) {
            emit connectionLost(QStringLiteral("无法连接 Janus: ") + m_webSocket.errorString());
        }
    });

    m_keepaliveTimer.setInterval(kKeepaliveIntervalMs);
    connect(&m_keepaliveTimer, &QTimer::timeout, this, [this] {
        if (m_sessionId != 0) {
            sendJanus(QStringLiteral("keepalive"), {}, 0, nullptr);
        }
    });
}

void JanusClient::connectAndJoin(const QUrl& serverUrl, qint64 roomId, const QString& display) {
    resetState();
    m_serverUrl = serverUrl;
    m_roomId = roomId;
    m_display = display;
    m_bLeaving = false;
    // 自选 32 位随机 publisher id:Janus 默认随机 uint64 可能超过 JSON double
    // 的 2^53 精度导致 id 解析失真,自选小整数彻底规避
    m_selfFeedId = QRandomGenerator::global()->bounded(1, 0x7FFFFFFF);

    // Janus 强制要求 WebSocket 子协议为 janus-protocol,否则握手被拒
    QWebSocketHandshakeOptions options;
    options.setSubprotocols({QStringLiteral("janus-protocol")});
    m_webSocket.open(serverUrl, options);
}

void JanusClient::onConnected() {
    // 第一步:创建会话
    sendJanus(QStringLiteral("create"), {}, 0, [this](const QJsonObject& response) {
        m_sessionId = response.value("data").toObject().value("id").toVariant().toLongLong();
        if (m_sessionId == 0) {
            emit serverError(QStringLiteral("创建 Janus 会话失败"));
            return;
        }
        m_keepaliveTimer.start();
        // 第二步:attach videoroom 插件,得到 publisher handle
        sendJanus(QStringLiteral("attach"), {{"plugin", kVideoRoomPlugin}}, 0,
                  [this](const QJsonObject& attachResponse) {
                      m_publisherHandle = attachResponse.value("data")
                                              .toObject()
                                              .value("id")
                                              .toVariant()
                                              .toLongLong();
                      if (m_publisherHandle == 0) {
                          emit serverError(QStringLiteral("attach videoroom 失败"));
                          return;
                      }
                      createRoomThenJoin();
                  });
    });
}

void JanusClient::createRoomThenJoin() {
    // 房间可能已由别人创建:426(不存在时的 join 错)/427(已存在) 都按流程继续
    const QJsonObject body{{"request", "create"}, {"room", static_cast<double>(m_roomId)},
                           {"publishers", 16},   {"bitrate", 1024 * 1024},
                           {"fir_freq", 10}};  // fir_freq:定期请求关键帧,新订阅者更快出图
    sendPluginMessage(m_publisherHandle, body, {}, [this](const QJsonObject&) {
        // 无论创建成功还是"房间已存在",都直接去 join(错误在 join 环节兜底)
        joinAsPublisher();
    });
}

void JanusClient::joinAsPublisher() {
    const QJsonObject body{{"request", "join"},
                           {"ptype", "publisher"},
                           {"room", static_cast<double>(m_roomId)},
                           {"id", static_cast<double>(m_selfFeedId)},
                           {"display", m_display}};
    // join 的结果以异步事件("joined")形式到达,不走 transaction 应答
    sendPluginMessage(m_publisherHandle, body, {}, nullptr);
}

void JanusClient::sendPublishOffer(const QString& sdp) {
    const QJsonObject body{{"request", "publish"}, {"audio", true}, {"video", true}};
    const QJsonObject jsep{{"type", "offer"}, {"sdp", sdp}};
    sendPluginMessage(m_publisherHandle, body, jsep, nullptr);  // answer 走 "configured" 事件
}

void JanusClient::subscribeToFeed(qint64 feedId, const QString& /*display*/) {
    if (m_feedToHandle.contains(feedId) || feedId == m_selfFeedId) {
        return;
    }
    // 每个订阅一个独立 handle(即一条独立 PeerConnection)
    sendJanus(QStringLiteral("attach"), {{"plugin", kVideoRoomPlugin}}, 0,
              [this, feedId](const QJsonObject& response) {
                  const qint64 handleId =
                      response.value("data").toObject().value("id").toVariant().toLongLong();
                  if (handleId == 0) {
                      return;
                  }
                  m_feedToHandle[feedId] = handleId;
                  m_handleToFeed[handleId] = feedId;
                  const QJsonObject body{{"request", "join"},
                                         {"ptype", "subscriber"},
                                         {"room", static_cast<double>(m_roomId)},
                                         {"feed", static_cast<double>(feedId)},
                                         {"private_id", static_cast<double>(m_privateId)}};
                  // Janus 将以 "attached" 事件回 offer(sendonly)
                  sendPluginMessage(handleId, body, {}, nullptr);
              });
}

void JanusClient::sendSubscribeAnswer(qint64 feedId, const QString& sdp) {
    const qint64 handleId = m_feedToHandle.value(feedId);
    if (handleId == 0) {
        return;
    }
    const QJsonObject body{{"request", "start"}};
    const QJsonObject jsep{{"type", "answer"}, {"sdp", sdp}};
    sendPluginMessage(handleId, body, jsep, nullptr);
}

void JanusClient::sendTrickle(const QString& peerTag, const QString& sdpMid, int sdpMLineIndex,
                              const QString& candidate) {
    const qint64 handleId = (peerTag == QLatin1String("pub"))
                                ? m_publisherHandle
                                : m_feedToHandle.value(peerTag.toLongLong());
    if (handleId == 0) {
        return;
    }
    const QJsonObject candidateObj{
        {"candidate", candidate}, {"sdpMid", sdpMid}, {"sdpMLineIndex", sdpMLineIndex}};
    sendJanus(QStringLiteral("trickle"), {{"candidate", candidateObj}}, handleId, nullptr);
}

void JanusClient::leave() {
    m_bLeaving = true;
    if (m_sessionId != 0 && m_publisherHandle != 0) {
        sendPluginMessage(m_publisherHandle, {{"request", "leave"}}, {}, nullptr);
        sendJanus(QStringLiteral("destroy"), {}, 0, nullptr);
    }
    m_keepaliveTimer.stop();
    m_webSocket.close();
}

void JanusClient::sendJanus(const QString& type, const QJsonObject& extra, qint64 handleId,
                            ResponseHandler handler) {
    const QString transaction = QStringLiteral("t%1").arg(++m_transactionSeq);
    QJsonObject msg = extra;
    msg["janus"] = type;
    msg["transaction"] = transaction;
    if (m_sessionId != 0 && type != QLatin1String("create")) {
        msg["session_id"] = static_cast<double>(m_sessionId);
    }
    if (handleId != 0) {
        msg["handle_id"] = static_cast<double>(handleId);
    }
    if (handler) {
        m_pendingTransactions[transaction] = std::move(handler);
    }
    m_webSocket.sendTextMessage(
        QString::fromUtf8(QJsonDocument(msg).toJson(QJsonDocument::Compact)));
}

void JanusClient::sendPluginMessage(qint64 handleId, const QJsonObject& body,
                                    const QJsonObject& jsep, ResponseHandler handler) {
    QJsonObject extra{{"body", body}};
    if (!jsep.isEmpty()) {
        extra["jsep"] = jsep;
    }
    sendJanus(QStringLiteral("message"), extra, handleId, std::move(handler));
}

void JanusClient::onTextMessage(const QString& text) {
    const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8());
    if (!doc.isObject()) {
        return;
    }
    const QJsonObject msg = doc.object();
    const QString janusType = msg.value("janus").toString();
    const QString transaction = msg.value("transaction").toString();

    if (janusType == QLatin1String("success") || janusType == QLatin1String("error")) {
        if (janusType == QLatin1String("error")) {
            emit serverError(msg.value("error").toObject().value("reason").toString());
        }
        if (auto handler = m_pendingTransactions.take(transaction)) {
            handler(msg);
        }
        return;
    }
    if (janusType == QLatin1String("ack")) {
        return;  // 异步请求已受理,结果稍后以 event 到达
    }
    if (janusType == QLatin1String("trickle")) {
        // Janus 侧的 ICE 候选(通常是 nat_1_1_mapping 后的宿主机地址)
        const qint64 sender = msg.value("sender").toVariant().toLongLong();
        const QJsonObject candidate = msg.value("candidate").toObject();
        if (candidate.value("completed").toBool()) {
            return;  // end-of-candidates 标记,无需处理
        }
        const QString peerTag = (sender == m_publisherHandle)
                                    ? QStringLiteral("pub")
                                    : QString::number(m_handleToFeed.value(sender));
        emit remoteCandidate(peerTag, candidate.value("sdpMid").toString(),
                             candidate.value("sdpMLineIndex").toInt(),
                             candidate.value("candidate").toString());
        return;
    }
    if (janusType == QLatin1String("event")) {
        const qint64 sender = msg.value("sender").toVariant().toLongLong();
        const QJsonObject data =
            msg.value("plugindata").toObject().value("data").toObject();
        handlePluginEvent(sender, data, msg.value("jsep").toObject());
        return;
    }
    // webrtcup/media/slowlink/hangup 等状态事件:demo 阶段仅忽略
}

void JanusClient::handlePluginEvent(qint64 senderHandle, const QJsonObject& data,
                                    const QJsonObject& jsep) {
    const QString videoroomEvent = data.value("videoroom").toString();

    if (senderHandle == m_publisherHandle) {
        if (videoroomEvent == QLatin1String("joined")) {
            // 成功入房:记下 private_id,订阅现存的所有 publisher
            m_privateId = data.value("private_id").toVariant().toLongLong();
            emit joined(m_selfFeedId);
            for (const auto& value : data.value("publishers").toArray()) {
                const QJsonObject publisher = value.toObject();
                const qint64 feedId = publisher.value("id").toVariant().toLongLong();
                const QString display = publisher.value("display").toString();
                emit publisherAdded(feedId, display);
                subscribeToFeed(feedId, display);
            }
            return;
        }
        if (data.contains("publishers")) {
            // 新发布者上线
            for (const auto& value : data.value("publishers").toArray()) {
                const QJsonObject publisher = value.toObject();
                const qint64 feedId = publisher.value("id").toVariant().toLongLong();
                const QString display = publisher.value("display").toString();
                emit publisherAdded(feedId, display);
                subscribeToFeed(feedId, display);
            }
        }
        if (data.contains("unpublished") || data.contains("leaving")) {
            const QJsonValue leavingValue =
                data.contains("unpublished") ? data.value("unpublished") : data.value("leaving");
            const qint64 feedId = leavingValue.toVariant().toLongLong();
            if (feedId > 0) {
                const qint64 handleId = m_feedToHandle.take(feedId);
                m_handleToFeed.remove(handleId);
                if (handleId != 0) {
                    sendJanus(QStringLiteral("detach"), {}, handleId, nullptr);
                }
                emit publisherRemoved(feedId);
            }
        }
        // publish offer 的应答(configured 事件携带 jsep answer)
        if (!jsep.isEmpty() && jsep.value("type").toString() == QLatin1String("answer")) {
            emit publishAnswerReady(jsep.value("sdp").toString());
        }
        if (videoroomEvent == QLatin1String("event") && data.contains("error")) {
            emit serverError(data.value("error").toString());
        }
        return;
    }

    // 订阅 handle:attached 事件带 Janus 的 offer
    const qint64 feedId = m_handleToFeed.value(senderHandle);
    if (feedId != 0 && !jsep.isEmpty() &&
        jsep.value("type").toString() == QLatin1String("offer")) {
        emit subscribeOfferReady(feedId, jsep.value("sdp").toString());
    }
}

void JanusClient::onDisconnected() {
    const bool bHadSession = m_sessionId != 0;
    resetState();
    if (!m_bLeaving && bHadSession) {
        emit connectionLost(QStringLiteral("与 Janus 的连接已断开"));
    }
}

void JanusClient::resetState() {
    m_keepaliveTimer.stop();
    m_sessionId = 0;
    m_publisherHandle = 0;
    m_privateId = 0;
    m_selfFeedId = 0;
    m_feedToHandle.clear();
    m_handleToFeed.clear();
    m_pendingTransactions.clear();
}
