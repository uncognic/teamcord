#include "voice/SharePicker.h"

#include "ui/Icons.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFormLayout>
#include <QGuiApplication>
#include <QLabel>
#include <QListWidget>
#include <QPushButton>
#include <QScreen>
#include <QSettings>
#include <QVBoxLayout>
#include <QWindowCapture>

namespace tc {

namespace {

struct Quality {
    const char *name;
    QSize size;
    int fps;
    int kbps;
};

const Quality qualities[] = {
    { QT_TRANSLATE_NOOP("SharePicker", "720p, 30 fps"), { 1280, 720 }, 30, 2500 },
    { QT_TRANSLATE_NOOP("SharePicker", "720p, 60 fps"), { 1280, 720 }, 60, 4000 },
    { QT_TRANSLATE_NOOP("SharePicker", "1080p, 30 fps"), { 1920, 1080 }, 30, 4500 },
    { QT_TRANSLATE_NOOP("SharePicker", "1080p, 60 fps"), { 1920, 1080 }, 60, 7000 },
    { QT_TRANSLATE_NOOP("SharePicker", "480p, 15 fps (slow connections)"), { 854, 480 }, 15, 800 },
};

constexpr int ScreenRole = Qt::UserRole + 1; // index into the screens, or -1
constexpr int WindowRole = Qt::UserRole + 2; // index into the windows, or -1

} // namespace

SharePicker::SharePicker(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Share Your Screen"));
    auto *layout = new QVBoxLayout(this);
    layout->addWidget(new QLabel(tr("Everyone in the call can watch it."), this));
    sources = new QListWidget(this);
    sources->setMinimumSize(420, 260);
    const QList<QScreen *> screens = QGuiApplication::screens();
    for (int i = 0; i < screens.size(); ++i) {
        const QSize px = screens[i]->size() * screens[i]->devicePixelRatio();
        auto *item = new QListWidgetItem(icons::get(QStringLiteral("screen")),
                                         tr("Screen %1: %2 (%3x%4)").arg(i + 1).arg(screens[i]->name()).arg(px.width()).arg(px.height()), sources);
        item->setData(ScreenRole, i);
        item->setData(WindowRole, -1);
    }
    windows = QWindowCapture::capturableWindows();
    for (int i = 0; i < windows.size(); ++i) {
        const QString title = windows[i].description().trimmed();
        if (title.isEmpty())
            continue;
        auto *item = new QListWidgetItem(title, sources);
        item->setData(ScreenRole, -1);
        item->setData(WindowRole, i);
    }
    sources->setCurrentRow(0);
    layout->addWidget(sources, 1);

    auto *form = new QFormLayout;
    quality = new QComboBox(this);
    for (const Quality &q : qualities)
        quality->addItem(tr(q.name));
    quality->setCurrentIndex(std::clamp(QSettings().value(QStringLiteral("voice/shareQuality"), 0).toInt(), 0, int(std::size(qualities)) - 1));
    form->addRow(tr("Quality"), quality);
    sound = new QCheckBox(tr("Include sound (everything playing except Teamcord)"), this);
    sound->setChecked(QSettings().value(QStringLiteral("voice/shareSound"), true).toBool());
    form->addRow(sound);
    layout->addLayout(form);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Cancel, this);
    QPushButton *go = buttons->addButton(tr("Go Live"), QDialogButtonBox::AcceptRole);
    go->setIcon(icons::get(QStringLiteral("screen")));
    go->setDefault(true);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        QSettings().setValue(QStringLiteral("voice/shareQuality"), quality->currentIndex());
        QSettings().setValue(QStringLiteral("voice/shareSound"), sound->isChecked());
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(sources, &QListWidget::itemDoubleClicked, go, &QPushButton::click);
    layout->addWidget(buttons);
}

QScreen *SharePicker::screen() const
{
    const QListWidgetItem *item = sources->currentItem();
    const int i = item ? item->data(ScreenRole).toInt() : -1;
    const QList<QScreen *> screens = QGuiApplication::screens();
    return i >= 0 && i < screens.size() ? screens[i] : nullptr;
}

QCapturableWindow SharePicker::window() const
{
    const QListWidgetItem *item = sources->currentItem();
    const int i = item ? item->data(WindowRole).toInt() : -1;
    return i >= 0 && i < windows.size() ? windows[i] : QCapturableWindow();
}

bool SharePicker::withSound() const
{
    return sound->isChecked();
}

VideoSource::Settings SharePicker::settings() const
{
    const Quality &q = qualities[std::clamp(quality->currentIndex(), 0, int(std::size(qualities)) - 1)];
    return VideoSource::Settings { q.size, q.fps, q.kbps };
}

} // namespace tc
