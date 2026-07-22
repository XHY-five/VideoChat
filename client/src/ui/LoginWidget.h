#pragma once

#include <QWidget>

class QLineEdit;
class QPushButton;
class QLabel;
class QComboBox;

// 登录页:选择媒体拓扑(Mesh 直连 / Janus SFU),输入服务器地址、房间号、用户 ID、昵称
class LoginWidget : public QWidget {
    Q_OBJECT
public:
    // 媒体拓扑:Mesh = 成员两两直连(自研信令转发 SDP/ICE);
    //          Sfu  = 所有人推一路流给 Janus,由它选择性转发
    enum class MediaMode { Mesh = 0, Sfu = 1 };

    explicit LoginWidget(QWidget* pParent = nullptr);

    // 显示错误提示(连接失败/userId 冲突等),并恢复按钮可点击
    void showError(const QString& message);
    void setBusy(bool bBusy);

signals:
    // iceServers:STUN/TURN 配置串(格式 "uri|user|pass;..."),可为空(仅局域网)
    void joinRequested(LoginWidget::MediaMode mode, const QUrl& serverUrl, const QString& roomId,
                       const QString& userId, const QString& nickname, const QString& iceServers);

private:
    QComboBox* m_pModeCombo = nullptr;
    QLineEdit* m_pServerEdit = nullptr;
    QLineEdit* m_pRoomEdit = nullptr;
    QLineEdit* m_pUserIdEdit = nullptr;
    QLineEdit* m_pNicknameEdit = nullptr;
    QLineEdit* m_pIceEdit = nullptr;
    QPushButton* m_pJoinButton = nullptr;
    QLabel* m_pStatusLabel = nullptr;
};
