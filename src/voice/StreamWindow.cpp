#include "voice/StreamWindow.h"

#include "ui/Theme.h"

#include <QCloseEvent>
#include <QKeyEvent>
#include <QLabel>
#include <QVBoxLayout>
#include <QVideoSink>
#include <QVideoWidget>

namespace tc {

StreamWindow::StreamWindow(const QString &key, const QString &title, QWidget *parent)
    : QWidget(parent, Qt::Window), streamKey(key)
{
    setAttribute(Qt::WA_DeleteOnClose);
    setWindowTitle(title);
    resize(960, 560);
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);
    // above the picture until there is one, and when something's up. (the video surface is
    // native on some systems, nothing can be drawn over it)
    status = new QLabel(tr("Connecting to the stream..."), this);
    status->setStyleSheet(QStringLiteral("QLabel { color: %1; background: %2; padding: 4px 8px; }")
                              .arg(theme::colors().textBright.name(), theme::colors().headerBg.name()));
    layout->addWidget(status);
    view = new QVideoWidget(this);
    view->setAspectRatioMode(Qt::KeepAspectRatio);
    view->installEventFilter(this);
    layout->addWidget(view, 1);
    view->setStyleSheet(QStringLiteral("background: black;"));
}

void StreamWindow::showFrame(const QVideoFrame &frame)
{
    view->videoSink()->setVideoFrame(frame);
    if (!gotPicture) {
        gotPicture = true;
        status->hide();
    }
}

void StreamWindow::setStatus(const QString &text)
{
    status->setText(text);
    status->setVisible(!text.isEmpty());
}

void StreamWindow::closeEvent(QCloseEvent *e)
{
    emit closed(streamKey);
    QWidget::closeEvent(e);
}

void StreamWindow::toggleFullScreen()
{
    if (isFullScreen())
        showNormal();
    else
        showFullScreen();
}

void StreamWindow::keyPressEvent(QKeyEvent *e)
{
    if (e->key() == Qt::Key_F11 || (e->key() == Qt::Key_Return && e->modifiers() & Qt::AltModifier)) {
        toggleFullScreen();
        return;
    }
    if (e->key() == Qt::Key_Escape && isFullScreen()) {
        showNormal();
        return;
    }
    QWidget::keyPressEvent(e);
}

bool StreamWindow::eventFilter(QObject *watched, QEvent *e)
{
    if (watched == view && e->type() == QEvent::MouseButtonDblClick) {
        toggleFullScreen();
        return true;
    }
    return QWidget::eventFilter(watched, e);
}

} // namespace tc
