#include "CrashGuard.h"
#include "model/Store.h"
#include "net/Client.h"
#include "net/Http.h"
#include "net/ImageCache.h"
#include "ui/Avatars.h"
#include "ui/Gallery.h"
#include "ui/MainWindow.h"
#include "ui/NotifySound.h"
#include "ui/Theme.h"
#ifdef TEAMCORD_VOICE
#include "voice/MediaClipPlayer.h"
#include "voice/OpusRecorder.h"
#include "voice/Sounds.h"
#endif

#include <QApplication>
#include <QCommandLineParser>
#include <QDateTime>
#include <QDesktopServices>
#include <QFileInfo>
#include <QMessageBox>
#include <QPushButton>
#include <QUrl>
#include <QDir>
#include <QFile>
#include <QStandardPaths>
#include <QTimer>

namespace {

// warnings and what calls are doing, in teamcord.log next to the settings. a fresh one each start,
// so it stays small and only says what this run did
QFile *logFile = nullptr;
QtMessageHandler previousHandler = nullptr;

void logToFile(QtMsgType type, const QMessageLogContext &context, const QString &message)
{
    if (logFile && type != QtDebugMsg) {
        static const char *names[] = { "debug", "warning", "critical", "fatal", "info" };
        const QByteArray line = QDateTime::currentDateTime().toString(QStringLiteral("HH:mm:ss.zzz ")).toUtf8() + names[type] + ": "
                                + message.toUtf8() + '\n';
        logFile->write(line);
        logFile->flush();
    }
    if (previousHandler)
        previousHandler(type, context, message);
}

void openLog()
{
    const QString dir = QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation);
    QDir().mkpath(dir);
    // the last run's stays one more run, in case it ended badly
    QFile::remove(dir + QStringLiteral("/teamcord.previous.log"));
    QFile::rename(dir + QStringLiteral("/teamcord.log"), dir + QStringLiteral("/teamcord.previous.log"));
    logFile = new QFile(dir + QStringLiteral("/teamcord.log"));
    if (!logFile->open(QIODevice::WriteOnly | QIODevice::Truncate | QIODevice::Text)) {
        delete logFile;
        logFile = nullptr;
        return;
    }
    previousHandler = qInstallMessageHandler(logToFile);
}

} // namespace

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("Teamcord"));
    QApplication::setOrganizationName(QStringLiteral("teamcord"));
    QApplication::setApplicationVersion(QStringLiteral("0.1.0"));
    openLog();
    tc::crashguard::install(QStandardPaths::writableLocation(QStandardPaths::AppLocalDataLocation) + QStringLiteral("/crashes"));

    QCommandLineParser args;
    args.addHelpOption();
    QCommandLineOption shotOpt(QStringLiteral("screenshot"), QStringLiteral("Render the window to a png and exit."),
                               QStringLiteral("file"));
    QCommandLineOption sizeOpt(QStringLiteral("size"), QStringLiteral("Window size, WxH."), QStringLiteral("size"),
                               QStringLiteral("1280x800"));
    QCommandLineOption galleryOpt(QStringLiteral("gallery"), QStringLiteral("Show every standard control (theme check)."));
    args.addOptions({ shotOpt, sizeOpt, galleryOpt });
    args.process(app);

    tc::theme::apply(app);
#ifdef TEAMCORD_VOICE
    // voice messages and audio files play in the chat
    tc::MediaClipPlayer clips;
    tc::ClipPlayer::setInstance(&clips);
    tc::OpusRecorder recorder;
    tc::ClipRecorder::setInstance(&recorder);
    tc::notifysound::setPlayer([](const QString &file) { tc::sounds::notification(file); });
#endif

    tc::Store store;
    tc::Http http;
    tc::ImageCache images(&http);
    tc::avatars::setImageCache(&images);
    tc::Client client(&store, &http);

    tc::MainWindow window(&store, &client);
    const QStringList wh = args.value(sizeOpt).split(QLatin1Char('x'));
    if (wh.size() == 2)
        window.resize(wh[0].toInt(), wh[1].toInt());

    QWidget *shown = &window;
    if (args.isSet(galleryOpt)) {
        shown = tc::makeGallery();
        shown->setAttribute(Qt::WA_DeleteOnClose);
    }
    shown->show();

    if (args.isSet(shotOpt)) {
        const QString path = args.value(shotOpt);
        QTimer::singleShot(500, &app, [shown, path] {
            shown->grab().save(path);
            QApplication::quit();
        });
    } else if (shown == &window) {
        // once the window is up, so the login dialog has something to sit on
        QTimer::singleShot(0, &window, [&window] { window.startSession(); });
        // the last run didn't end well: say where what it left is
        if (const QString left = tc::crashguard::previousCrash(); !left.isEmpty())
            QTimer::singleShot(500, &window, [&window, left] {
                QMessageBox box(QMessageBox::Warning, QObject::tr("Teamcord"),
                                QObject::tr("Teamcord closed unexpectedly last time."), QMessageBox::Close, &window);
                box.setInformativeText(QObject::tr("What it left behind is in the folder below, with the log of that run "
                                                   "(teamcord.previous.log). Sending them along with a bug report helps find it."));
                box.setDetailedText(left);
                QPushButton *open = box.addButton(QObject::tr("Open Folder"), QMessageBox::ActionRole);
                box.exec();
                if (box.clickedButton() == open) {
                    const QFileInfo fi(left);
                    QDesktopServices::openUrl(QUrl::fromLocalFile(fi.isDir() ? left : fi.absolutePath()));
                }
            });
    }
    const int code = app.exec();
    tc::crashguard::cleanExit();
    return code;
}
