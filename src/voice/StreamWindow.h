#pragma once

#include <QVideoFrame>
#include <QWidget>

class QLabel;
class QVideoWidget;

namespace tc {

// someone's go live, in a window of its own. double click (or F11) for full screen, Esc back
class StreamWindow : public QWidget
{
    Q_OBJECT
public:
    StreamWindow(const QString &key, const QString &title, QWidget *parent = nullptr);

    QString key() const { return streamKey; }
    void showFrame(const QVideoFrame &frame);
    // a line over the picture: connecting, paused, ended and why
    void setStatus(const QString &text);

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
    bool gotPicture = false;
};

} // namespace tc
