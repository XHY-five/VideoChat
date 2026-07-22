#include "RtcController.h"

#include <QMetaObject>

namespace {

// SDP 回调的上下文:一次性使用,回调后立即释放
struct SdpContext {
    RtcController* pController;
    bool bIsOffer;
};

}  // namespace

RtcController::RtcController(QObject* pParent) : QObject(pParent) {}

RtcController::~RtcController() {
    stopSession();
}

QStringList RtcController::enumerateCameras() {
    char names[2048] = {0};
    const int count = rtcEnumCameras(names, sizeof(names));
    QStringList result;
    if (count > 0) {
        result = QString::fromUtf8(names).split(QLatin1Char('\n'), Qt::SkipEmptyParts);
    }
    return result;
}

bool RtcController::startEngine(int cameraIndex) {
    stopSession();
    m_pEngine = rtcEngineCreate(&RtcController::onCandidateTrampoline,
                                &RtcController::onFrameTrampoline,
                                &RtcController::onLogTrampoline, this,
                                m_iceServers.toUtf8().constData());
    if (!m_pEngine) {
        emit rtcError(QStringLiteral("WebRTC 引擎初始化失败"));
        return false;
    }
    if (rtcStartLocalMedia(m_pEngine, cameraIndex) != 0) {
        emit rtcError(QStringLiteral("摄像头打开失败(不存在或被其它程序占用),将只接收不发送视频"));
        // 不中断:没有摄像头也允许进房只收流
    }
    return true;
}

bool RtcController::startSession(const QStringList& existingMemberIds, int cameraIndex) {
    if (!startEngine(cameraIndex)) {
        return false;
    }
    // 我是新加入者:向每个既有成员发 Offer(见头文件的防冲突规则)
    for (const QString& memberId : existingMemberIds) {
        addPeer(memberId, true);
        createOffer(memberId);
    }
    return true;
}

void RtcController::addPeer(const QString& peerId, bool bPublish) {
    if (m_pEngine) {
        rtcPeerAdd(m_pEngine, peerId.toUtf8().constData(), bPublish ? 1 : 0);
    }
}

void RtcController::createOffer(const QString& peerId) {
    if (m_pEngine) {
        rtcPeerCreateOffer(m_pEngine, peerId.toUtf8().constData(),
                           &RtcController::onOfferSdpTrampoline, new SdpContext{this, true});
    }
}

void RtcController::removePeer(const QString& userId) {
    if (m_pEngine) {
        rtcPeerRemove(m_pEngine, userId.toUtf8().constData());
    }
}

void RtcController::stopSession() {
    if (m_pEngine) {
        rtcEngineDestroy(m_pEngine);
        m_pEngine = nullptr;
    }
}

void RtcController::setCameraEnabled(bool bEnabled) {
    if (m_pEngine) {
        rtcSetCameraEnabled(m_pEngine, bEnabled ? 1 : 0);
    }
}

void RtcController::setMicEnabled(bool bEnabled) {
    if (m_pEngine) {
        rtcSetMicEnabled(m_pEngine, bEnabled ? 1 : 0);
    }
}

void RtcController::onOfferReceived(const QString& from, const QString& sdp) {
    if (!m_pEngine) {
        return;
    }
    // 既有成员视角:新人发来 Offer,此刻才为对方建 PeerConnection。
    // (SFU 订阅路径已由 addPeer 预建,这里的 Add 幂等直通)
    const QByteArray peerId = from.toUtf8();
    rtcPeerAdd(m_pEngine, peerId.constData(), 1);
    rtcPeerAcceptOffer(m_pEngine, peerId.constData(), sdp.toUtf8().constData(),
                       &RtcController::onAnswerSdpTrampoline, new SdpContext{this, false});
}

void RtcController::onAnswerReceived(const QString& from, const QString& sdp) {
    if (m_pEngine) {
        rtcPeerAcceptAnswer(m_pEngine, from.toUtf8().constData(), sdp.toUtf8().constData());
    }
}

void RtcController::onCandidateReceived(const QString& from, const QString& candidate,
                                        const QString& sdpMid, int sdpMLineIndex) {
    if (m_pEngine) {
        rtcPeerAddCandidate(m_pEngine, from.toUtf8().constData(), sdpMid.toUtf8().constData(),
                            sdpMLineIndex, candidate.toUtf8().constData());
    }
}

void RtcController::onUserLeft(const QString& userId) {
    removePeer(userId);
}

// ==== C 回调蹦床:全部先深拷贝参数,再 QueuedConnection 切回主线程 ====

void RtcController::onCandidateTrampoline(void* pContext, const char* pPeerId,
                                          const char* pSdpMid, int sdpMLineIndex,
                                          const char* pCandidate) {
    auto* pSelf = static_cast<RtcController*>(pContext);
    const QString peerId = QString::fromUtf8(pPeerId);
    const QString sdpMid = QString::fromUtf8(pSdpMid);
    const QString candidate = QString::fromUtf8(pCandidate);
    QMetaObject::invokeMethod(
        pSelf,
        [pSelf, peerId, candidate, sdpMid, sdpMLineIndex] {
            emit pSelf->candidateReady(peerId, candidate, sdpMid, sdpMLineIndex);
        },
        Qt::QueuedConnection);
}

void RtcController::onFrameTrampoline(void* pContext, const char* pPeerId, const uint8_t* pArgb,
                                      int width, int height) {
    auto* pSelf = static_cast<RtcController*>(pContext);
    const QString peerId = QString::fromUtf8(pPeerId);
    // 深拷贝像素:回调返回后 DLL 会复用缓冲区。ARGB32 内存布局与 libyuv ARGB 一致
    QImage frame(pArgb, width, height, width * 4, QImage::Format_ARGB32);
    QImage copy = frame.copy();
    QMetaObject::invokeMethod(
        pSelf,
        [pSelf, peerId, copy] {
            if (peerId.isEmpty()) {
                emit pSelf->localFrameReady(copy);
            } else {
                emit pSelf->remoteFrameReady(peerId, copy);
            }
        },
        Qt::QueuedConnection);
}

void RtcController::onLogTrampoline(void* /*pContext*/, const char* pMessage) {
    qInfo("[rtc] %s", pMessage);
}

void RtcController::onOfferSdpTrampoline(void* pSdpContext, const char* pPeerId,
                                         const char* pSdp) {
    std::unique_ptr<SdpContext> context(static_cast<SdpContext*>(pSdpContext));
    if (!pSdp) {
        return;  // 生成失败,引擎已打日志
    }
    RtcController* pSelf = context->pController;
    const QString peerId = QString::fromUtf8(pPeerId);
    const QString sdp = QString::fromUtf8(pSdp);
    QMetaObject::invokeMethod(
        pSelf, [pSelf, peerId, sdp] { emit pSelf->offerReady(peerId, sdp); },
        Qt::QueuedConnection);
}

void RtcController::onAnswerSdpTrampoline(void* pSdpContext, const char* pPeerId,
                                          const char* pSdp) {
    std::unique_ptr<SdpContext> context(static_cast<SdpContext*>(pSdpContext));
    if (!pSdp) {
        return;
    }
    RtcController* pSelf = context->pController;
    const QString peerId = QString::fromUtf8(pPeerId);
    const QString sdp = QString::fromUtf8(pSdp);
    QMetaObject::invokeMethod(
        pSelf, [pSelf, peerId, sdp] { emit pSelf->answerReady(peerId, sdp); },
        Qt::QueuedConnection);
}
