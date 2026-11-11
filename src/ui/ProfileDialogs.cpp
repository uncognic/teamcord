#include "ui/ProfileDialogs.h"

#include "model/Store.h"
#include "net/Client.h"
#include "ui/Avatars.h"

#include <QBuffer>
#include <QComboBox>
#include <QDateTime>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFileDialog>
#include <QFormLayout>
#include <QImageReader>
#include <QLabel>
#include <QLineEdit>
#include <QMessageBox>
#include <QPlainTextEdit>
#include <QPointer>
#include <QPushButton>
#include <QVBoxLayout>

namespace tc::profiledialogs {

void customStatus(Client *client, QWidget *parent)
{
    QDialog d(parent);
    d.setWindowTitle(QObject::tr("Set a Custom Status"));
    auto *form = new QFormLayout(&d);
    const Client::CustomStatus now = client->customStatus();
    auto *emoji = new QLineEdit(now.emoji, &d);
    emoji->setPlaceholderText(QObject::tr("an emoji, or nothing"));
    emoji->setMaxLength(16);
    emoji->setFixedWidth(120);
    auto *text = new QLineEdit(now.text, &d);
    text->setPlaceholderText(QObject::tr("What's happening?"));
    text->setMaxLength(128);
    text->setMinimumWidth(280);
    auto *clear = new QComboBox(&d);
    // how long, in minutes. -1 is until midnight
    const QList<std::pair<QString, int>> lasts { { QObject::tr("Don't clear"), 0 },  { QObject::tr("30 minutes"), 30 },
                                                 { QObject::tr("1 hour"), 60 },      { QObject::tr("4 hours"), 240 },
                                                 { QObject::tr("Today"), -1 } };
    for (const auto &[label, minutes] : lasts)
        clear->addItem(label, minutes);
    form->addRow(QObject::tr("Emoji"), emoji);
    form->addRow(QObject::tr("Status"), text);
    form->addRow(QObject::tr("Clear after"), clear);
    if (now.expiresMs > 0)
        form->addRow(new QLabel(QObject::tr("Clears by itself at %1.").arg(
                                    QDateTime::fromMSecsSinceEpoch(now.expiresMs).toString(QStringLiteral("HH:mm, d MMM"))),
                                &d));
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, &d);
    QPushButton *remove = buttons->addButton(QObject::tr("Clear Status"), QDialogButtonBox::ResetRole);
    remove->setEnabled(!now.isEmpty());
    form->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::accepted, &d, &QDialog::accept);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &d, &QDialog::reject);
    bool wipe = false;
    QObject::connect(remove, &QPushButton::clicked, &d, [&] {
        wipe = true;
        d.accept();
    });
    if (d.exec() != QDialog::Accepted)
        return;
    Client::CustomStatus next;
    if (!wipe) {
        next.text = text->text().trimmed();
        next.emoji = emoji->text().trimmed();
        const int minutes = clear->currentData().toInt();
        if (minutes > 0)
            next.expiresMs = QDateTime::currentMSecsSinceEpoch() + qint64(minutes) * 60000;
        else if (minutes < 0)
            next.expiresMs = QDateTime(QDate::currentDate().addDays(1), QTime(0, 0)).toMSecsSinceEpoch();
    }
    client->setCustomStatus(next);
}

void editProfile(Client *client, const Store *store, QWidget *parent)
{
    const User self = store->users.value(store->selfId);
    auto *d = new QDialog(parent);
    d->setAttribute(Qt::WA_DeleteOnClose);
    d->setWindowTitle(QObject::tr("Edit Profile"));
    auto *form = new QFormLayout(d);

    auto *picture = new QLabel(d);
    picture->setFixedSize(64, 64);
    picture->setPixmap(avatars::user(*store, store->selfId, 64, d->devicePixelRatioF()));
    auto *choose = new QPushButton(QObject::tr("Change..."), d);
    auto *pictureRow = new QHBoxLayout;
    pictureRow->addWidget(picture);
    pictureRow->addWidget(choose, 0, Qt::AlignVCenter);
    pictureRow->addStretch(1);
    form->addRow(QObject::tr("Picture"), pictureRow);

    auto *name = new QLineEdit(self.displayName, d);
    name->setPlaceholderText(self.name);
    name->setMaxLength(32);
    form->addRow(QObject::tr("Display name"), name);
    auto *pronouns = new QLineEdit(d);
    pronouns->setMaxLength(40);
    pronouns->setPlaceholderText(QObject::tr("they/them, or nothing"));
    form->addRow(QObject::tr("Pronouns"), pronouns);
    auto *about = new QPlainTextEdit(d);
    about->setMinimumSize(320, 110);
    form->addRow(QObject::tr("About me"), about);
    auto *note = new QLabel(QObject::tr("Your username and email are changed on discord.com."), d);
    form->addRow(note);
    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Save | QDialogButtonBox::Cancel, d);
    form->addRow(buttons);
    QObject::connect(buttons, &QDialogButtonBox::rejected, d, &QDialog::reject);

    // what's there now: pronouns and about me come with the profile
    QPointer<QDialog> alive(d);
    client->fetchProfile(store->selfId, 0, [alive, pronouns, about](const Client::Profile &p) {
        if (!alive)
            return;
        if (pronouns->text().isEmpty())
            pronouns->setText(p.pronouns);
        if (about->toPlainText().isEmpty())
            about->setPlainText(p.bio);
    });

    auto png = std::make_shared<QByteArray>();
    QObject::connect(choose, &QPushButton::clicked, d, [d, picture, png] {
        const QString path = QFileDialog::getOpenFileName(d, QObject::tr("Choose a Picture"), QString(),
                                                          QObject::tr("Images (*.png *.jpg *.jpeg *.gif *.webp *.bmp)"));
        if (path.isEmpty())
            return;
        QImageReader reader(path);
        reader.setAutoTransform(true);
        QImage img = reader.read();
        if (img.isNull()) {
            QMessageBox::warning(d, QObject::tr("Edit Profile"), QObject::tr("That picture couldn't be read."));
            return;
        }
        // the middle square of it, at the size discord keeps
        const int side = qMin(img.width(), img.height());
        img = img.copy((img.width() - side) / 2, (img.height() - side) / 2, side, side)
                  .scaled(512, 512, Qt::KeepAspectRatio, Qt::SmoothTransformation);
        QBuffer buf(png.get());
        buf.open(QIODevice::WriteOnly);
        img.save(&buf, "PNG");
        picture->setPixmap(QPixmap::fromImage(img.scaled(64, 64, Qt::KeepAspectRatio, Qt::SmoothTransformation)));
    });
    QObject::connect(buttons, &QDialogButtonBox::accepted, d, [d, client, name, pronouns, about, png, buttons, alive] {
        buttons->setEnabled(false);
        client->updateProfile(name->text(), pronouns->text().trimmed(), about->toPlainText().trimmed(), *png, [alive, buttons](const QString &error) {
            if (!alive)
                return;
            if (error.isEmpty()) {
                alive->accept();
                return;
            }
            buttons->setEnabled(true);
            QMessageBox::warning(alive, QObject::tr("Edit Profile"), QObject::tr("Couldn't save: %1").arg(error));
        });
    });
    d->show();
}

} // namespace tc::profiledialogs
