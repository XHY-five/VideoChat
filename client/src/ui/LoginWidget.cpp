#include "LoginWidget.h"

#include <QComboBox>
#include <QFormLayout>
#include <QLabel>
#include <QLineEdit>
#include <QPushButton>
#include <QRandomGenerator>
#include <QUrl>
#include <QVBoxLayout>

LoginWidget::LoginWidget(QWidget* pParent) : QWidget(pParent) {
    m_pModeCombo = new QComboBox(this);
    m_pModeCombo->addItem(QStringLiteral("P2P Mesh(自研信令,两两直连)"));
    m_pModeCombo->addItem(QStringLiteral("SFU(Janus VideoRoom 转发)"));

    m_pServerEdit = new QLineEdit(QStringLiteral("ws://127.0.0.1:9000"), this);
    // 切换模式时自动带出对应服务器的默认地址
    connect(m_pModeCombo, &QComboBox::currentIndexChanged, this, [this](int index) {
        m_pServerEdit->setText(index == static_cast<int>(MediaMode::Sfu)
                                   ? QStringLiteral("ws://127.0.0.1:8188")
                                   : QStringLiteral("ws://127.0.0.1:9000"));
    });
    m_pRoomEdit = new QLineEdit(QStringLiteral("1001"), this);
    // userId 需要在房间内唯一(SDP/ICE 转发按它寻址),默认给个随机后缀避免冲突
    m_pUserIdEdit = new QLineEdit(
        QStringLiteral("user%1").arg(QRandomGenerator::global()->bounded(1000, 9999)), this);
    m_pNicknameEdit = new QLineEdit(this);
    m_pNicknameEdit->setPlaceholderText(QStringLiteral("你的昵称"));

    // STUN/TURN(coturn)。局域网演示可留空;跨网时填 turn 地址保证兜底连通
    m_pIceEdit = new QLineEdit(QStringLiteral("turn:100.68.243.22:3478|demo|demo123"), this);
    m_pIceEdit->setPlaceholderText(QStringLiteral("uri|user|pass;... 可留空"));

    m_pJoinButton = new QPushButton(QStringLiteral("加入房间"), this);
    m_pStatusLabel = new QLabel(this);
    m_pStatusLabel->setStyleSheet(QStringLiteral("color: red;"));
    m_pStatusLabel->setWordWrap(true);

    auto* pForm = new QFormLayout;
    pForm->addRow(QStringLiteral("模式"), m_pModeCombo);
    pForm->addRow(QStringLiteral("服务器"), m_pServerEdit);
    pForm->addRow(QStringLiteral("房间号"), m_pRoomEdit);
    pForm->addRow(QStringLiteral("用户 ID"), m_pUserIdEdit);
    pForm->addRow(QStringLiteral("昵称"), m_pNicknameEdit);
    pForm->addRow(QStringLiteral("ICE"), m_pIceEdit);

    auto* pLayout = new QVBoxLayout(this);
    pLayout->addStretch();
    pLayout->addLayout(pForm);
    pLayout->addWidget(m_pJoinButton);
    pLayout->addWidget(m_pStatusLabel);
    pLayout->addStretch();
    pLayout->setContentsMargins(80, 20, 80, 20);

    connect(m_pJoinButton, &QPushButton::clicked, this, [this] {
        const auto mode = static_cast<MediaMode>(m_pModeCombo->currentIndex());
        const QString roomId = m_pRoomEdit->text().trimmed();
        const QString userId = m_pUserIdEdit->text().trimmed();
        if (roomId.isEmpty() || userId.isEmpty()) {
            showError(QStringLiteral("房间号和用户 ID 不能为空"));
            return;
        }
        // Janus VideoRoom 默认房间号是数字
        bool bNumeric = false;
        roomId.toLongLong(&bNumeric);
        if (mode == MediaMode::Sfu && !bNumeric) {
            showError(QStringLiteral("SFU 模式下房间号必须是数字(Janus 限制)"));
            return;
        }
        QString nickname = m_pNicknameEdit->text().trimmed();
        if (nickname.isEmpty()) {
            nickname = userId;
        }
        m_pStatusLabel->clear();
        setBusy(true);
        emit joinRequested(mode, QUrl(m_pServerEdit->text().trimmed()), roomId, userId, nickname,
                           m_pIceEdit->text().trimmed());
    });
}

void LoginWidget::showError(const QString& message) {
    m_pStatusLabel->setText(message);
    setBusy(false);
}

void LoginWidget::setBusy(bool bBusy) {
    m_pJoinButton->setEnabled(!bBusy);
    m_pJoinButton->setText(bBusy ? QStringLiteral("连接中...") : QStringLiteral("加入房间"));
}
