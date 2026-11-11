#pragma once

#include "model/Types.h"

#include <QVideoFrame>
#include <QWidget>

#include <functional>

class QLabel;
class QVideoWidget;

namespace tc {

// someone's go live, in a window of its own. double click (or F11) for full screen, Esc back
class StreamWindow : public QWidget
{
    Q_OBJECT
public:
    // ownerId: whose stream, for its sound controls (0: our own preview, no sound)
    StreamWindow(const QString &key, const QString &title, Snowflake ownerId = 0, QWidget *parent = nullptr);

    QString key() const { return streamKey; }
    void showFrame(const QVideoFrame &frame);
    // a line over the picture: connecting, paused, ended and why
    void setStatus(const QString &text);
    // the mute and volume again, changed somewhere else
    void refreshSound()
    {
        if (soundRefresh)
            soundRefresh();
    }

signals:
    // closed by the user: stop watching
    void closed(const QString &key);

protected:
    void closeEvent(QCloseEvent *e) override;
    void keyPressEvent(QKeyEvent *e) override;
    bool eventFilter(QObject *watched, QEvent *e) override;

private:
    void toggleFullScreen();

    QString streamKey;
    QVideoWidget *view;
    QLabel *status;
    Snowflake owner = 0;
    std::function<void()> soundRefresh;
    class QToolButton *muteButton = nullptr;
    bool gotPicture = false;
};

} // namespace tc
