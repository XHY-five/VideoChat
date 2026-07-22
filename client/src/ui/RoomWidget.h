#pragma once

#include <QHash>
#include <QWidget>

class QGridLayout;
class QListWidget;
class QLabel;
class VideoTileWidget;

// 房间页:左侧视频宫格(本地预览 + 每个远端一路视频),右侧成员列表,
// 底部摄像头/麦克风开关。宫格按 ceil(sqrt(n)) 列近正方形排布,成员增减实时重排。
class RoomWidget : public QWidget {
    Q_OBJECT
public:
    explicit RoomWidget(QWidget* pParent = nullptr);

    void enterRoom(const QString& roomId, const QString& selfUserId, const QString& selfNickname);
    void addMember(const QString& userId, const QString& nickname);
    void removeMember(const QString& userId);
    void clearRoom();

    // 视频帧入口(Qt 主线程调用)
    void setLocalFrame(const QImage& frame);
    void setRemoteFrame(const QString& userId, const QImage& frame);

signals:
    void leaveRequested();
    void cameraToggled(bool bEnabled);
    void micToggled(bool bEnabled);

private:
    void relayoutGrid();

    QGridLayout* m_pGridLayout = nullptr;
    QListWidget* m_pMemberList = nullptr;
    QLabel* m_pTitleLabel = nullptr;
    QHash<QString, VideoTileWidget*> m_tiles;  // userId -> 宫格块
    QStringList m_tileOrder;                   // 加入顺序,保证重排稳定
    QString m_selfUserId;                      // 本地预览帧路由到自己的块
};
