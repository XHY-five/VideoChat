#pragma once

#include <QImage>
#include <QWidget>

// 单个视频宫格块:渲染一路视频(本地预览或远端解码流)+ 底部昵称条。
// 没有帧时显示深色背景 + 居中昵称(对端关摄像头/尚未连通时的兜底画面)。
class VideoTileWidget : public QWidget {
    Q_OBJECT
public:
    explicit VideoTileWidget(const QString& nickname, QWidget* pParent = nullptr);

    // 收到新帧:保存并触发重绘。QImage 隐式共享,拷贝代价仅为引用计数
    void setFrame(const QImage& frame);
    void clearFrame();

protected:
    void paintEvent(QPaintEvent* pEvent) override;

private:
    QString m_nickname;
    QImage m_frame;
};
