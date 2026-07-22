#pragma once

#include <QMainWindow>
#include <QUrl>

class QStackedWidget;
class LoginWidget;
class RoomWidget;
class SignalingClient;
class JanusClient;
class RtcController;

// 主窗口:登录页 <-> 房间页 切换。
// 两条媒体路径共用同一个 RtcController(引擎),仅信令来源不同:
//   Mesh: SignalingClient(自研服务器) 转发 SDP/ICE,成员两两直连
//   SFU : JanusClient(VideoRoom) —— 发布 1 路上行,按 feed 订阅下行
class MainWindow : public QMainWindow {
    Q_OBJECT
public:
    explicit MainWindow(QWidget* pParent = nullptr);

private:
    void setupMeshPath();
    void setupSfuPath();
    void backToLogin(const QString& errorMessage);
    // 断线处理:在房间内断线 -> 指数退避自动重连(1/2/4/8/16s,最多 5 次);
    // 从未成功入房的连接失败 -> 直接回登录页
    void onConnectionLost(const QString& reason);
    void rejoin();

    QStackedWidget* m_pStack = nullptr;
    LoginWidget* m_pLoginWidget = nullptr;
    RoomWidget* m_pRoomWidget = nullptr;
    SignalingClient* m_pSignaling = nullptr;
    JanusClient* m_pJanus = nullptr;
    RtcController* m_pRtc = nullptr;

    bool m_bSfuMode = false;
    // 完整入房参数留档,断线重连时原样重放
    QUrl m_serverUrl;
    QString m_roomId;
    QString m_userId;
    QString m_nickname;

    bool m_bWasInRoom = false;   // 只有"曾成功入房"的断线才触发重连
    int m_reconnectAttempt = 0;  // 当前重试次数(成功入房后清零)
};
