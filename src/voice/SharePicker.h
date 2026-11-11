#pragma once

#include "voice/VideoSource.h"

#include <QCapturableWindow>
#include <QDialog>

class QCheckBox;
class QComboBox;
class QListWidget;
class QScreen;

namespace tc {

// what to share before going live: a screen or a window, and how good
class SharePicker : public QDialog
{
    Q_OBJECT
public:
    explicit SharePicker(QWidget *parent = nullptr);

    // one of these is set once accepted
    QScreen *screen() const;
    QCapturableWindow window() const;
    VideoSource::Settings settings() const;
    // what the computer plays goes with it
    bool withSound() const;

private:
    QListWidget *sources;
    QComboBox *quality;
    QCheckBox *sound;
    QList<QCapturableWindow> windows;
};

} // namespace tc
