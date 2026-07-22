#include "RoomWidget.h"

#include "VideoTileWidget.h"

#include <QGridLayout>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QVBoxLayout>

#include <cmath>

RoomWidget::RoomWidget(QWidget* pParent) : QWidget(pParent) {
    m_pTitleLabel = new QLabel(this);

    auto* pGridHost = new QWidget(this);
    m_pGridLayout = new QGridLayout(pGridHost);
    m_pGridLayout->setSpacing(6);

    m_pMemberList = new QListWidget(this);
    m_pMemberList->setFixedWidth(180);

    // 摄像头/麦克风开关:checkable,disabled 时轨道发黑帧/静音(不销毁采集链路)
    auto* pCameraButton = new QPushButton(QStringLiteral("摄像头:开"), this);
    pCameraButton->setCheckable(true);
    pCameraButton->setChecked(true);
    connect(pCameraButton, &QPushButton::toggled, this, [this, pCameraButton](bool bChecked) {
        pCameraButton->setText(bChecked ? QStringLiteral("摄像头:开") : QStringLiteral("摄像头:关"));
        emit cameraToggled(bChecked);
    });
    auto* pMicButton = new QPushButton(QStringLiteral("麦克风:开"), this);
    pMicButton->setCheckable(true);
    pMicButton->setChecked(true);
    connect(pMicButton, &QPushButton::toggled, this, [this, pMicButton](bool bChecked) {
        pMicButton->setText(bChecked ? QStringLiteral("麦克风:开") : QStringLiteral("麦克风:关"));
        emit micToggled(bChecked);
    });

    auto* pLeaveButton = new QPushButton(QStringLiteral("离开房间"), this);
    connect(pLeaveButton, &QPushButton::clicked, this, &RoomWidget::leaveRequested);

    auto* pRightLayout = new QVBoxLayout;
    pRightLayout->addWidget(new QLabel(QStringLiteral("成员列表"), this));
    pRightLayout->addWidget(m_pMemberList);
    pRightLayout->addWidget(pCameraButton);
    pRightLayout->addWidget(pMicButton);
    pRightLayout->addWidget(pLeaveButton);

    auto* pCenterLayout = new QHBoxLayout;
    pCenterLayout->addWidget(pGridHost, 1);
    pCenterLayout->addLayout(pRightLayout);

    auto* pLayout = new QVBoxLayout(this);
    pLayout->addWidget(m_pTitleLabel);
    pLayout->addLayout(pCenterLayout, 1);
}

void RoomWidget::enterRoom(const QString& roomId, const QString& selfUserId,
                           const QString& selfNickname) {
    clearRoom();
    m_selfUserId = selfUserId;
    m_pTitleLabel->setText(QStringLiteral("房间 %1").arg(roomId));
    addMember(selfUserId, selfNickname + QStringLiteral("(我)"));
}

void RoomWidget::addMember(const QString& userId, const QString& nickname) {
    if (m_tiles.contains(userId)) {
        return;
    }
    auto* pTile = new VideoTileWidget(nickname, this);
    m_tiles.insert(userId, pTile);
    m_tileOrder.append(userId);

    auto* pItem = new QListWidgetItem(QStringLiteral("%1 (%2)").arg(nickname, userId), m_pMemberList);
    pItem->setData(Qt::UserRole, userId);

    relayoutGrid();
}

void RoomWidget::removeMember(const QString& userId) {
    VideoTileWidget* pTile = m_tiles.take(userId);
    if (!pTile) {
        return;
    }
    m_tileOrder.removeAll(userId);
    m_pGridLayout->removeWidget(pTile);
    pTile->deleteLater();

    for (int i = 0; i < m_pMemberList->count(); ++i) {
        if (m_pMemberList->item(i)->data(Qt::UserRole).toString() == userId) {
            delete m_pMemberList->takeItem(i);
            break;
        }
    }
    relayoutGrid();
}

void RoomWidget::clearRoom() {
    for (VideoTileWidget* pTile : m_tiles) {
        m_pGridLayout->removeWidget(pTile);
        pTile->deleteLater();
    }
    m_tiles.clear();
    m_tileOrder.clear();
    m_pMemberList->clear();
    m_selfUserId.clear();
}

void RoomWidget::setLocalFrame(const QImage& frame) {
    if (VideoTileWidget* pTile = m_tiles.value(m_selfUserId)) {
        pTile->setFrame(frame);
    }
}

void RoomWidget::setRemoteFrame(const QString& userId, const QImage& frame) {
    if (VideoTileWidget* pTile = m_tiles.value(userId)) {
        pTile->setFrame(frame);
    }
}

void RoomWidget::relayoutGrid() {
    // 近正方形宫格:列数 = ceil(sqrt(成员数))
    const int count = static_cast<int>(m_tileOrder.size());
    if (count == 0) {
        return;
    }
    const int columns = static_cast<int>(std::ceil(std::sqrt(static_cast<double>(count))));
    for (int i = 0; i < count; ++i) {
        VideoTileWidget* pTile = m_tiles.value(m_tileOrder.at(i));
        m_pGridLayout->removeWidget(pTile);
        m_pGridLayout->addWidget(pTile, i / columns, i % columns);
    }
}
