#include "VideoTileWidget.h"

#include <QPainter>

VideoTileWidget::VideoTileWidget(const QString& nickname, QWidget* pParent)
    : QWidget(pParent), m_nickname(nickname) {
    setMinimumSize(240, 180);
}

void VideoTileWidget::setFrame(const QImage& frame) {
    m_frame = frame;
    update();  // 请求重绘(合并多次到下一次绘制事件,不会阻塞采集/解码回调链)
}

void VideoTileWidget::clearFrame() {
    m_frame = QImage();
    update();
}

void VideoTileWidget::paintEvent(QPaintEvent* /*pEvent*/) {
    QPainter painter(this);
    painter.fillRect(rect(), QColor(0x20, 0x28, 0x30));

    if (!m_frame.isNull()) {
        // 保持宽高比缩放居中(letterbox),避免画面拉伸变形
        const QSize scaled = m_frame.size().scaled(size(), Qt::KeepAspectRatio);
        const QRect target(QPoint((width() - scaled.width()) / 2, (height() - scaled.height()) / 2),
                           scaled);
        painter.setRenderHint(QPainter::SmoothPixmapTransform);
        painter.drawImage(target, m_frame);
    } else {
        painter.setPen(Qt::white);
        painter.drawText(rect(), Qt::AlignCenter, m_nickname);
    }

    // 底部昵称条
    const QRect nameBar(0, height() - 24, width(), 24);
    painter.fillRect(nameBar, QColor(0, 0, 0, 130));
    painter.setPen(Qt::white);
    painter.drawText(nameBar.adjusted(6, 0, -6, 0), Qt::AlignVCenter | Qt::AlignLeft, m_nickname);
}
