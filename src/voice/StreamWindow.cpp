#include "voice/StreamWindow.h"

#include "ui/Theme.h"

#include "ui/Icons.h"
#include "voice/VoiceConnection.h"

#include <QCloseEvent>
#include <QHBoxLayout>
#include <QSlider>
#include <QToolButton>
#include <QKeyEvent>
#include <QLabel>
#include <QVBoxLayout>
#include <QVideoSink>
#include <QVideoWidget>

namespace tc {

StreamWindow::StreamWindow(const QString &key, const QString &title, Snowflake ownerId, QWidget *parent)
    : QWidget(parent, Qt::Window), streamKey(key), owner(ownerId)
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
    if (!owner)
        return;
    // the stream's sound: mute, and how loud (just for us)
    auto *bar = new QWidget(this);
    bar->setObjectName(QStringLiteral("streamBar"));
    bar->setStyleSheet(QStringLiteral("#streamBar { background: %1; border-top: 1px solid %2; }")
                           .arg(theme::colors().headerBg.name(), theme::colors().border.name()));
    auto *bl = new QHBoxLayout(bar);
    bl->setContentsMargins(4, 2, 8, 2);
    bl->setSpacing(4);
    auto *mute = new QToolButton(bar);
    mute->setCheckable(true);
    mute->setAutoRaise(true);
    muteButton = mute;
    auto *slider = new QSlider(Qt::Horizontal, bar);
    slider->setRange(0, 200);
    slider->setFixedWidth(140);
    slider->setValue(qRound(VoiceConnection::streamVolume(owner) * 100));
    auto *value = new QLabel(bar);
    value->setMinimumWidth(QFontMetrics(value->font()).horizontalAdvance(QStringLiteral("200%")));
    const auto refresh = [this, mute, slider, value] {
        const bool off = VoiceConnection::streamMuted(owner);
        mute->setChecked(off);
        mute->setIcon(icons::get(off ? QStringLiteral("speaker-off") : QStringLiteral("speaker")));
        mute->setToolTip(off ? tr("Unmute the stream (M)") : tr("Mute the stream (M)"));
        slider->setEnabled(!off);
        value->setText(QStringLiteral("%1%").arg(slider->value()));
    };
    refresh();
    connect(mute, &QToolButton::toggled, this, [this, refresh](bool on) {
        VoiceConnection::setStreamMuted(owner, on);
        refresh();
    });
    connect(slider, &QSlider::valueChanged, this, [this, refresh](int v) {
        VoiceConnection::setStreamVolume(owner, v / 100.0);
        refresh();
    });
    bl->addWidget(mute);
    bl->addWidget(slider);
    bl->addWidget(value);
    bl->addStretch(1);
    layout->addWidget(bar);
    // muted from elsewhere (the voice channel's menu) while open
    soundRefresh = refresh;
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
    // m mutes the stream's sound, as in a video player
    if (e->key() == Qt::Key_M && e->modifiers() == Qt::NoModifier && muteButton) {
        muteButton->toggle();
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
