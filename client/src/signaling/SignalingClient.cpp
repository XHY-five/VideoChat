#include "SignalingClient.h"

#include <QJsonArray>
#include <QJsonDocument>
#include <QJsonObject>

SignalingClient::SignalingClient(QObject* pParent) : QObject(pParent) {
    connect(&m_webSocket, &QWebSocket::connected, this, &SignalingClient::onConnected);
    connect(&m_webSocket, &QWebSocket::disconnected, this, &SignalingClient::onDisconnected);
    connect(&m_webSocket, &QWebSocket::textMessageReceived, this, &SignalingClient::onTextMessage);
    connect(&m_webSocket, &QWebSocket::errorOccurred, this, &SignalingClient::onSocketError);
}

void SignalingClient::connectAndJoin(const QUrl& serverUrl, const QString& roomId,
                                     const QString& userId, const QString& nickname) {
    m_roomId = roomId;
    m_userId = userId;
    m_nickname = nickname;
    m_bInRoom = false;
    m_bLeaving = false;
    m_webSocket.open(serverUrl);  // 异步连接,成功后在 onConnected 里发 join
}

void SignalingClient::onConnected() {
    // WebSocket 握手完成,立即申请加入房间
    sendJson({{"type", "join"}, {"roomId", m_roomId}, {"userId", m_userId}, {"nickname", m_nickname}});
}

void SignalingClient::leave() {
    m_bLeaving = true;
    if (m_bInRoom) {
        sendJson({{"type", "leave"}});
    }
    m_bInRoom = false;
    m_webSocket.close();
}

void SignalingClient::sendOffer(const QString& to, const QString& sdp) {
    sendJson({{"type", "offer"}, {"to", to}, {"sdp", sdp}});
}

void SignalingClient::sendAnswer(const QString& to, const QString& sdp) {
    sendJson({{"type", "answer"}, {"to", to}, {"sdp", sdp}});
}

void SignalingClient::sendCandidate(const QString& to, const QString& candidate,
                                    const QString& sdpMid, int sdpMLineIndex) {
    sendJson({{"type", "candidate"},
              {"to", to},
              {"candidate", candidate},
              {"sdpMid", sdpMid},
              {"sdpMLineIndex", sdpMLineIndex}});
}

void SignalingClient::sendJson(const QJsonObject& msg) {
    m_webSocket.sendTextMessage(QString::fromUtf8(QJsonDocument(msg).toJson(QJsonDocument::Compact)));
}

void SignalingClient::onDisconnected() {
    const bool bWasInRoom = m_bInRoom;
    m_bInRoom = false;
    // 主动 leave 引起的断开是正常流程;其余情况(网络异常/服务器崩溃)上报给 UI
    if (!m_bLeaving && bWasInRoom) {
        emit connectionLost(QStringLiteral("与服务器的连接已断开"));
    }
}

void SignalingClient::onSocketError(QAbstractSocket::SocketError /*error*/) {
    if (!m_bLeaving && !m_bInRoom) {
        // 连接阶段就失败(服务器没开/地址错误)
        emit connectionLost(QStringLiteral("无法连接服务器: ") + m_webSocket.errorString());
    }
}

// 服务器消息分发:按 type 转成对应信号,UI 层只关心信号不关心 JSON
void SignalingClient::onTextMessage(const QString& text) {
    const QJsonDocument doc = QJsonDocument::fromJson(text.toUtf8());
    if (!doc.isObject()) {
        return;
    }
    const QJsonObject msg = doc.object();
    const QString type = msg.value("type").toString();

    if (type == QLatin1String("joined")) {
        m_bInRoom = true;
        QList<RoomMember> members;
        for (const auto& value : msg.value("members").toArray()) {
            const QJsonObject memberObj = value.toObject();
            members.append({memberObj.value("userId").toString(), memberObj.value("nickname").toString()});
        }
        emit joined(msg.value("roomId").toString(), members);
    } else if (type == QLatin1String("user-joined")) {
        emit userJoined({msg.value("userId").toString(), msg.value("nickname").toString()});
    } else if (type == QLatin1String("user-left")) {
        emit userLeft(msg.value("userId").toString());
    } else if (type == QLatin1String("offer")) {
        emit offerReceived(msg.value("from").toString(), msg.value("sdp").toString());
    } else if (type == QLatin1String("answer")) {
        emit answerReceived(msg.value("from").toString(), msg.value("sdp").toString());
    } else if (type == QLatin1String("candidate")) {
        emit candidateReceived(msg.value("from").toString(), msg.value("candidate").toString(),
                               msg.value("sdpMid").toString(), msg.value("sdpMLineIndex").toInt());
    } else if (type == QLatin1String("error")) {
        emit serverError(msg.value("reason").toString());
    }
}
