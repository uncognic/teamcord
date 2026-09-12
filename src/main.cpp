#include "model/Store.h"
#include "net/Client.h"
#include "net/Http.h"
#include "net/ImageCache.h"
#include "ui/Avatars.h"
#include "ui/Gallery.h"
#include "ui/MainWindow.h"
#include "ui/Theme.h"

#include <QApplication>
#include <QCommandLineParser>
#include <QTimer>

int main(int argc, char **argv)
{
    QApplication app(argc, argv);
    QApplication::setApplicationName(QStringLiteral("Teamcord"));
    QApplication::setOrganizationName(QStringLiteral("teamcord"));
    QApplication::setApplicationVersion(QStringLiteral("0.1.0"));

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
    }
    return app.exec();
}
