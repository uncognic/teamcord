#include "ui/Licenses.h"

#include "ui/Theme.h"

#include <QCoreApplication>
#include <QDialog>
#include <QDialogButtonBox>
#include <QFile>
#include <QHBoxLayout>
#include <QLabel>
#include <QListWidget>
#include <QPlainTextEdit>
#include <QVBoxLayout>

namespace tc::licenses {

namespace {

QString tr(const char *text)
{
    return QCoreApplication::translate("Licenses", text);
}

struct Part {
    const char *name;
    const char *about; // what it's for and under what, above the text
    const char *file;  // in the resources
};

// in the order someone looking would care about
const Part parts[] = {
    { "Teamcord", "This program. GNU General Public License, version 3.", ":/license/LICENSE" },
    { "Qt 6", "The interface toolkit, used under the GNU Lesser General Public License, version 3, linked dynamically so it can "
              "be replaced. Its source is at https://download.qt.io. Help > About Qt has more.",
      ":/ui/licenses/lgpl-3.0.txt" },
    { "QtKeychain", "Keeps the login token in the system's credential store. Copyright (C) 2011-2015 Frank Osterfeld. "
                    "BSD 3-Clause License.",
      ":/ui/licenses/qtkeychain.txt" },
    { "curl-impersonate", "The HTTP library everything goes through. MIT License.", ":/ui/licenses/curl-impersonate.txt" },
    { "curl", "Part of curl-impersonate. curl license.", ":/ui/licenses/curl.txt" },
    { "BoringSSL", "TLS, in curl-impersonate, and the cryptography under libdave on Windows. Apache License 2.0, with the other notices below.", ":/ui/licenses/boringssl.txt" },
    { "nghttp2", "HTTP/2, part of curl-impersonate. MIT License.", ":/ui/licenses/nghttp2.txt" },
    { "nghttp3", "HTTP/3, part of curl-impersonate. MIT License.", ":/ui/licenses/nghttp3.txt" },
    { "ngtcp2", "QUIC, part of curl-impersonate. MIT License.", ":/ui/licenses/ngtcp2.txt" },
    { "c-ares", "DNS, part of curl-impersonate. MIT License.", ":/ui/licenses/cares.txt" },
    { "Brotli", "Compression, part of curl-impersonate. MIT License.", ":/ui/licenses/brotli.txt" },
    { "zlib", "Compression, part of curl-impersonate. zlib License.", ":/ui/licenses/zlib.txt" },
    { "Zstandard", "Compression, part of curl-impersonate. BSD License.", ":/ui/licenses/zstd.txt" },
    { "Opus", "The audio codec for calls. BSD License.", ":/ui/licenses/opus.txt" },
    { "libdave", "Discord's end to end encryption for calls. Copyright (c) 2024 Discord. MIT License.", ":/ui/licenses/libdave.txt" },
    { "MLS++", "The group key exchange under libdave. BSD 2-Clause License.", ":/ui/licenses/mlspp.txt" },
    { "JSON for Modern C++", "Used by MLS++. MIT License.", ":/ui/licenses/nlohmann-json.txt" },
    { "RNNoise", "Noise suppression for the microphone. Copyright Jean-Marc Valin, Xiph.Org Foundation and others. BSD 3-Clause License.",
      ":/ui/licenses/rnnoise.txt" },
    { "Unicode emoji data", "The emoji picker's list, made from the Unicode Consortium's emoji-test.txt. Unicode License v3.",
      ":/ui/licenses/unicode.txt" },
};

QString read(const char *path)
{
    QFile f(QString::fromLatin1(path));
    return f.open(QIODevice::ReadOnly) ? QString::fromUtf8(f.readAll()) : tr("(missing from this build)");
}

} // namespace

void show(QWidget *parent)
{
    QDialog dialog(parent);
    dialog.setWindowTitle(tr("Third-Party Licenses"));
    dialog.resize(760, 520);
    auto *root = new QVBoxLayout(&dialog);
    auto *intro = new QLabel(tr("Teamcord is free software under the GPL v3. It's built on these, each under its own terms:"), &dialog);
    intro->setWordWrap(true);
    root->addWidget(intro);

    auto *row = new QHBoxLayout;
    auto *list = new QListWidget(&dialog);
    list->setFixedWidth(170);
    for (const Part &p : parts)
        list->addItem(QString::fromUtf8(p.name));
    row->addWidget(list);
    auto *right = new QVBoxLayout;
    auto *about = new QLabel(&dialog);
    about->setWordWrap(true);
    about->setTextInteractionFlags(Qt::TextSelectableByMouse);
    right->addWidget(about);
    auto *text = new QPlainTextEdit(&dialog);
    text->setReadOnly(true);
    text->setLineWrapMode(QPlainTextEdit::NoWrap);
    QFont mono(QStringLiteral("Consolas"));
    mono.setStyleHint(QFont::Monospace);
    mono.setPointSize(theme::uiFont().pointSize());
    text->setFont(mono);
    right->addWidget(text, 1);
    row->addLayout(right, 1);
    root->addLayout(row, 1);

    QObject::connect(list, &QListWidget::currentRowChanged, &dialog, [about, text](int i) {
        if (i < 0 || i >= int(std::size(parts)))
            return;
        about->setText(QString::fromUtf8(parts[i].about));
        text->setPlainText(read(parts[i].file));
    });
    list->setCurrentRow(0);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Close, &dialog);
    QObject::connect(buttons, &QDialogButtonBox::rejected, &dialog, &QDialog::reject);
    root->addWidget(buttons);
    dialog.exec();
}

} // namespace tc::licenses
