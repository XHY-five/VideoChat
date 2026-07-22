#include "MainWindow.h"

#include "rtc/RtcController.h"
#include "signaling/JanusClient.h"
#include "signaling/SignalingClient.h"
#include "ui/LoginWidget.h"
#include "ui/RoomWidget.h"

#include <QStackedWidget>
#include <QStatusBar>
#include <QTimer>

// peer 标签约定:SFU 发布连接用固定标签 "pub",订阅连接用 feedId 十进制字符串;
// Mesh 模式直接用对方 userId。RtcController 对标签不感知,只做透传
static const QString kPublisherTag = QStringLiteral("pub");

MainWindow::MainWindow(QWidget* pParent) : QMainWindow(pParent) {
    setWindowTitle(QStringLiteral("VideoChat"));
    resize(960, 640);

    m_pLoginWidget = new LoginWidget(this);
    m_pRoomWidget = new RoomWidget(this);
    m_pStack = new QStackedWidget(this);
    m_pStack->addWidget(m_pLoginWidget);
    m_pStack->addWidget(m_pRoomWidget);
    setCentralWidget(m_pStack);

    m_pSignaling = new SignalingClient(this);
    m_pJanus = new JanusClient(this);
    m_pRtc = new RtcController(this);

    // 登录:按模式分流到自研信令(Mesh)或 Janus(SFU)
    connect(m_pLoginWidget, &LoginWidget::joinRequested, this,
            [this](LoginWidget::MediaMode mode, const QUrl& serverUrl, const QString& roomId,
                   const QString& userId, const QString& nickname, const QString& iceServers) {
                m_bSfuMode = (mode == LoginWidget::MediaMode::Sfu);
                m_serverUrl = serverUrl;
                m_roomId = roomId;
                m_userId = userId;
                m_nickname = nickname;
                m_pRtc->setIceServers(iceServers);  // 下次 startEngine 生效
                if (m_bSfuMode) {
                    m_pJanus->connectAndJoin(serverUrl, roomId.toLongLong(), nickname);
                } else {
                    m_pSignaling->connectAndJoin(serverUrl, roomId, userId, nickname);
                }
            });

    setupMeshPath();
    setupSfuPath();

    // ==== 两种模式共用的接线 ====
    connect(m_pRtc, &RtcController::localFrameReady, m_pRoomWidget, &RoomWidget::setLocalFrame);
    connect(m_pRtc, &RtcController::remoteFrameReady, m_pRoomWidget, &RoomWidget::setRemoteFrame);
    connect(m_pRoomWidget, &RoomWidget::cameraToggled, m_pRtc, &RtcController::setCameraEnabled);
    connect(m_pRoomWidget, &RoomWidget::micToggled, m_pRtc, &RtcController::setMicEnabled);
    connect(m_pRtc, &RtcController::rtcError, this,
            [this](const QString& message) { statusBar()->showMessage(message, 8000); });

    // 主动离开:断媒体、按模式通知对应服务器、回登录页
    connect(m_pRoomWidget, &RoomWidget::leaveRequested, this, [this] {
        m_bWasInRoom = false;  // 主动离开,取消任何进行中的重连
        m_reconnectAttempt = 0;
        m_pRtc->stopSession();
        if (m_bSfuMode) {
            m_pJanus->leave();
        } else {
            m_pSignaling->leave();
        }
        backToLogin({});
    });
}

// ==== Mesh:自研信令服务器转发 SDP/ICE,成员两两直连 ====
void MainWindow::setupMeshPath() {
    connect(m_pSignaling, &SignalingClient::joined, this,
            [this](const QString& roomId, const QList<RoomMember>& members) {
                m_bWasInRoom = true;
                m_reconnectAttempt = 0;  // 入房成功,重连计数清零
                m_pLoginWidget->setBusy(false);
                m_pRoomWidget->enterRoom(roomId, m_pSignaling->userId(), m_pSignaling->nickname());
                QStringList memberIds;
                for (const RoomMember& member : members) {
                    m_pRoomWidget->addMember(member.userId, member.nickname);
                    memberIds.append(member.userId);
                }
                m_pStack->setCurrentWidget(m_pRoomWidget);
                m_pRtc->startSession(memberIds, 0);  // 默认第 0 个摄像头
            });

    connect(m_pSignaling, &SignalingClient::offerReceived, m_pRtc,
            &RtcController::onOfferReceived);
    connect(m_pSignaling, &SignalingClient::answerReceived, m_pRtc,
            &RtcController::onAnswerReceived);
    connect(m_pSignaling, &SignalingClient::candidateReceived, m_pRtc,
            &RtcController::onCandidateReceived);

    // RtcController 产出的 SDP/ICE 按模式路由(Mesh -> 信令服务器)
    connect(m_pRtc, &RtcController::offerReady, this, [this](const QString& to, const QString& sdp) {
        if (m_bSfuMode) {
            m_pJanus->sendPublishOffer(sdp);  // SFU 只有发布连接会主动发 offer
        } else {
            m_pSignaling->sendOffer(to, sdp);
        }
    });
    connect(m_pRtc, &RtcController::answerReady, this,
            [this](const QString& to, const QString& sdp) {
                if (m_bSfuMode) {
                    m_pJanus->sendSubscribeAnswer(to.toLongLong(), sdp);
                } else {
                    m_pSignaling->sendAnswer(to, sdp);
                }
            });
    connect(m_pRtc, &RtcController::candidateReady, this,
            [this](const QString& to, const QString& candidate, const QString& sdpMid,
                   int sdpMLineIndex) {
                if (m_bSfuMode) {
                    m_pJanus->sendTrickle(to, sdpMid, sdpMLineIndex, candidate);
                } else {
                    m_pSignaling->sendCandidate(to, candidate, sdpMid, sdpMLineIndex);
                }
            });

    connect(m_pSignaling, &SignalingClient::userJoined, this, [this](const RoomMember& member) {
        m_pRoomWidget->addMember(member.userId, member.nickname);
    });
    connect(m_pSignaling, &SignalingClient::userLeft, this, [this](const QString& userId) {
        m_pRoomWidget->removeMember(userId);
        m_pRtc->removePeer(userId);
    });
    connect(m_pSignaling, &SignalingClient::serverError, this, [this](const QString& reason) {
        if (!m_pSignaling->bIsInRoom()) {
            m_pSignaling->leave();
            backToLogin(QStringLiteral("服务器拒绝: ") + reason);
        }
    });
    connect(m_pSignaling, &SignalingClient::connectionLost, this,
            [this](const QString& reason) { onConnectionLost(reason); });
}

// ==== SFU:Janus VideoRoom,1 路上行 + N-1 路下行 ====
void MainWindow::setupSfuPath() {
    // 入房成功:启动引擎,建发布连接并向 Janus 发 offer
    connect(m_pJanus, &JanusClient::joined, this, [this](qint64 selfFeedId) {
        m_bWasInRoom = true;
        m_reconnectAttempt = 0;
        m_pLoginWidget->setBusy(false);
        m_pRoomWidget->enterRoom(m_roomId, QString::number(selfFeedId), m_nickname);
        m_pStack->setCurrentWidget(m_pRoomWidget);
        if (m_pRtc->startEngine(0)) {  // 默认第 0 个摄像头
            m_pRtc->addPeer(kPublisherTag, true);
            m_pRtc->createOffer(kPublisherTag);
        }
    });

    // Janus 对 publish offer 的 answer
    connect(m_pJanus, &JanusClient::publishAnswerReady, this,
            [this](const QString& sdp) { m_pRtc->onAnswerReceived(kPublisherTag, sdp); });

    // 房间里出现发布者:建 UI 块 + 预建纯下行 PeerConnection(等 Janus 的 offer)
    connect(m_pJanus, &JanusClient::publisherAdded, this,
            [this](qint64 feedId, const QString& display) {
                const QString feedTag = QString::number(feedId);
                m_pRoomWidget->addMember(feedTag, display);
                m_pRtc->addPeer(feedTag, false);
            });

    // Janus 的订阅 offer(sendonly) -> 引擎应答(recvonly)
    connect(m_pJanus, &JanusClient::subscribeOfferReady, this,
            [this](qint64 feedId, const QString& sdp) {
                m_pRtc->onOfferReceived(QString::number(feedId), sdp);
            });

    connect(m_pJanus, &JanusClient::publisherRemoved, this, [this](qint64 feedId) {
        const QString feedTag = QString::number(feedId);
        m_pRoomWidget->removeMember(feedTag);
        m_pRtc->removePeer(feedTag);
    });

    // Janus 侧 trickle 候选 -> 引擎
    connect(m_pJanus, &JanusClient::remoteCandidate, this,
            [this](const QString& peerTag, const QString& sdpMid, int sdpMLineIndex,
                   const QString& candidate) {
                m_pRtc->onCandidateReceived(peerTag, candidate, sdpMid, sdpMLineIndex);
            });

    connect(m_pJanus, &JanusClient::serverError, this, [this](const QString& reason) {
        statusBar()->showMessage(QStringLiteral("Janus: ") + reason, 8000);
    });
    connect(m_pJanus, &JanusClient::connectionLost, this,
            [this](const QString& reason) { onConnectionLost(reason); });
}

void MainWindow::onConnectionLost(const QString& reason) {
    m_pRtc->stopSession();  // 旧 PeerConnection 全部作废(重连后重新协商)
    if (!m_bWasInRoom) {
        backToLogin(reason);  // 从未成功入房(如首次连接失败),不做自动重连
        return;
    }
    ++m_reconnectAttempt;
    if (m_reconnectAttempt > 5) {
        m_bWasInRoom = false;
        backToLogin(QStringLiteral("重连失败(已尝试 5 次): ") + reason);
        return;
    }
    // 指数退避:1/2/4/8/16 秒。避免服务器刚崩溃时被重连风暴打死
    const int delaySeconds = 1 << (m_reconnectAttempt - 1);
    statusBar()->showMessage(QStringLiteral("连接断开,%1 秒后第 %2/5 次重连...")
                                 .arg(delaySeconds)
                                 .arg(m_reconnectAttempt));
    QTimer::singleShot(delaySeconds * 1000, this, [this] {
        if (m_bWasInRoom) {  // 期间用户可能已手动离开
            rejoin();
        }
    });
}

void MainWindow::rejoin() {
    statusBar()->showMessage(QStringLiteral("正在重连..."));
    // 重放入房参数:入房成功即触发 joined 流程,媒体链路整体重建
    if (m_bSfuMode) {
        m_pJanus->connectAndJoin(m_serverUrl, m_roomId.toLongLong(), m_nickname);
    } else {
        m_pSignaling->connectAndJoin(m_serverUrl, m_roomId, m_userId, m_nickname);
    }
}

void MainWindow::backToLogin(const QString& errorMessage) {
    m_bWasInRoom = false;  // 回到登录页即放弃自动重连
    m_pRtc->stopSession();
    m_pRoomWidget->clearRoom();
    m_pStack->setCurrentWidget(m_pLoginWidget);
    if (errorMessage.isEmpty()) {
        m_pLoginWidget->setBusy(false);
    } else {
        m_pLoginWidget->showError(errorMessage);
    }
}
