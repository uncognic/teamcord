#include "ui/PreferencesDialog.h"

#include "net/ImageCache.h"
#include "ui/Avatars.h"
#include "ui/Icons.h"
#include "ui/Theme.h"

#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QFontComboBox>
#include <QFormLayout>
#include <QGroupBox>
#include <QHBoxLayout>
#include <QLabel>
#include <QLineEdit>
#include <QListWidget>
#include <QLocale>
#include <QPushButton>
#include <QSpinBox>
#include <QStackedWidget>
#include <QVBoxLayout>

#ifdef TEAMCORD_VOICE
#include <QAudioDevice>
#include <QMediaDevices>
#endif

namespace tc {

PreferencesDialog::PreferencesDialog(QWidget *parent)
    : QDialog(parent)
{
    setWindowTitle(tr("Preferences"));
    setAttribute(Qt::WA_DeleteOnClose);

    auto *root = new QVBoxLayout(this);
    root->setContentsMargins(6, 6, 6, 6);
    root->setSpacing(6);
    auto *body = new QHBoxLayout;
    body->setSpacing(6);
    root->addLayout(body, 1);

    pageList = new QListWidget(this);
    pageList->setFixedWidth(120);
    pageList->setIconSize(QSize(14, 14));
    body->addWidget(pageList);
    stack = new QStackedWidget(this);
    body->addWidget(stack, 1);
    connect(pageList, &QListWidget::currentRowChanged, stack, &QStackedWidget::setCurrentIndex);

    buildPages();
    pageList->setCurrentRow(0);

    auto *buttons = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel | QDialogButtonBox::Apply
                                             | QDialogButtonBox::RestoreDefaults,
                                         this);
    buttons->button(QDialogButtonBox::RestoreDefaults)->setToolTip(tr("Put this page's options back to how they start out"));
    root->addWidget(buttons);
    connect(buttons, &QDialogButtonBox::accepted, this, [this] {
        apply();
        accept();
    });
    connect(buttons, &QDialogButtonBox::rejected, this, &QDialog::reject);
    connect(buttons->button(QDialogButtonBox::Apply), &QPushButton::clicked, this, &PreferencesDialog::apply);
    connect(buttons->button(QDialogButtonBox::RestoreDefaults), &QPushButton::clicked, this,
            &PreferencesDialog::restoreDefaults);
}

PreferencesDialog::Page &PreferencesDialog::addPage(const QString &title, const QString &icon)
{
    Page page;
    page.widget = new QWidget;
    auto *cols = new QHBoxLayout(page.widget);
    cols->setContentsMargins(0, 0, 0, 0);
    cols->setSpacing(8);
    for (QVBoxLayout *&col : page.columns) {
        col = new QVBoxLayout;
        col->setSpacing(6);
        cols->addLayout(col, 1);
    }
    stack->addWidget(page.widget);
    new QListWidgetItem(icons::get(icon), title, pageList);
    pages.push_back(page);
    return pages.back();
}

QGroupBox *PreferencesDialog::addGroup(Page &page, int column, const QString &title)
{
    auto *box = new QGroupBox(title, page.widget);
    auto *form = new QFormLayout(box);
    form->setContentsMargins(8, 6, 8, 6);
    form->setVerticalSpacing(3);
    form->setLabelAlignment(Qt::AlignLeft);
    form->setFieldGrowthPolicy(QFormLayout::FieldsStayAtSizeHint);
    page.columns[column]->addWidget(box);
    return box;
}

void PreferencesDialog::check(Page &page, QGroupBox *group, Prefs::Key key, const QString &label, const QString &tip)
{
    auto *box = new QCheckBox(label, group);
    box->setToolTip(tip);
    box->setChecked(pref(key));
    static_cast<QFormLayout *>(group->layout())->addRow(box);
    read.insert(key, [box] { return QVariant(box->isChecked()); });
    write.insert(key, [box](const QVariant &v) { box->setChecked(v.toBool()); });
    page.keys << key;
}

void PreferencesDialog::spin(Page &page, QGroupBox *group, Prefs::Key key, const QString &label, int min, int max,
                             const QString &suffix, const QString &tip)
{
    auto *box = new QSpinBox(group);
    box->setRange(min, max);
    box->setSuffix(suffix);
    box->setValue(prefInt(key));
    box->setToolTip(tip);
    box->setMinimumWidth(70);
    static_cast<QFormLayout *>(group->layout())->addRow(label, box);
    read.insert(key, [box] { return QVariant(box->value()); });
    write.insert(key, [box](const QVariant &v) { box->setValue(v.toInt()); });
    page.keys << key;
}

void PreferencesDialog::combo(Page &page, QGroupBox *group, Prefs::Key key, const QString &label,
                              const QList<std::pair<QString, QVariant>> &options, const QString &tip)
{
    auto *box = new QComboBox(group);
    for (const auto &[text, value] : options)
        box->addItem(text, value);
    box->setToolTip(tip);
    const auto select = [box](const QVariant &v) {
        for (int i = 0; i < box->count(); ++i)
            if (box->itemData(i) == v)
                box->setCurrentIndex(i);
    };
    select(Prefs::instance().value(key));
    static_cast<QFormLayout *>(group->layout())->addRow(label, box);
    read.insert(key, [box] { return box->currentData(); });
    write.insert(key, select);
    page.keys << key;
}

void PreferencesDialog::line(Page &page, QGroupBox *group, Prefs::Key key, const QString &label, const QString &placeholder,
                             const QString &tip)
{
    auto *edit = new QLineEdit(group);
    edit->setText(Prefs::instance().text(key));
    edit->setPlaceholderText(placeholder);
    edit->setToolTip(tip);
    edit->setMinimumWidth(140);
    static_cast<QFormLayout *>(group->layout())->addRow(label, edit);
    read.insert(key, [edit] { return QVariant(edit->text().trimmed()); });
    write.insert(key, [edit](const QVariant &v) { edit->setText(v.toString()); });
    page.keys << key;
}

void PreferencesDialog::fontFamily(Page &page, QGroupBox *group, Prefs::Key key, const QString &label)
{
    // the first entry is the interface font, saved as empty so it follows that one
    auto *box = new QFontComboBox(group);
    box->setEditable(false);
    box->insertItem(0, tr("(interface font)"));
    const QString family = Prefs::instance().text(key);
    const auto select = [box](const QVariant &v) {
        const QString f = v.toString();
        box->setCurrentIndex(f.isEmpty() ? 0 : qMax(0, box->findText(f)));
    };
    select(family);
    box->setMaximumWidth(170);
    static_cast<QFormLayout *>(group->layout())->addRow(label, box);
    read.insert(key, [box] { return QVariant(box->currentIndex() == 0 ? QString() : box->currentText()); });
    write.insert(key, select);
    page.keys << key;
}

void PreferencesDialog::note(QGroupBox *group, const QString &text)
{
    auto *label = new QLabel(text, group);
    label->setWordWrap(true);
    label->setFont(theme::smallFont());
    label->setStyleSheet(QStringLiteral("color: %1;").arg(theme::colors().textDim.name()));
    static_cast<QFormLayout *>(group->layout())->addRow(label);
}

void PreferencesDialog::buildPages()
{
    Page &general = addPage(tr("General"), QStringLiteral("gear"));

    QGroupBox *display = addGroup(general, 0, tr("Chat Display"));
    check(general, display, Prefs::ShowImages, tr("Show images in chat"),
          tr("Attached pictures as thumbnails. Off, they're file rows you click to open"));
    check(general, display, Prefs::ShowEmbeds, tr("Show link previews in chat"));
    check(general, display, Prefs::ShowChatAvatars, tr("Show avatars in chat"));
    check(general, display, Prefs::CustomEmojiImages, tr("Show custom emoji as images"),
          tr("Off, they're written as :name:"));
    check(general, display, Prefs::JumboEmoji, tr("Large emoji in emoji-only messages"));
    check(general, display, Prefs::OpenImagesInViewer, tr("Open pictures in Teamcord's viewer"),
          tr("Off, clicking one opens it in the browser"));
    combo(general, display, Prefs::AnimateEmoji, tr("Animated emoji"),
          { { tr("Don't animate"), 0 }, { tr("Animate while Teamcord is active"), 1 }, { tr("Always animate"), 2 } });
    check(general, display, Prefs::DayDividers, tr("Show day dividers"));
    check(general, display, Prefs::UnreadDivider, tr("Mark where new messages start"),
          tr("A red line above the first message you hadn't read when you opened the channel"));
    spin(general, display, Prefs::ExtraSpacing, tr("Extra message spacing"), 0, 12, tr(" px"));

    QGroupBox *time = addGroup(general, 1, tr("Timestamps"));
    combo(general, time, Prefs::Clock24h, tr("Clock"), { { tr("24 hour (13:05)"), true }, { tr("12 hour (1:05 PM)"), false } });
    check(general, time, Prefs::ShowSeconds, tr("Show seconds"));

    Page &chat = addPage(tr("Chat"), QStringLiteral("chat"));
    QGroupBox *writing = addGroup(chat, 0, tr("Writing"));
    combo(chat, writing, Prefs::CtrlEnterSends, tr("Send with"),
          { { tr("Enter (Shift+Enter for a new line)"), false }, { tr("Ctrl+Enter (Enter for a new line)"), true } });
    check(chat, writing, Prefs::ReplyMention, tr("Mention the author when replying"),
          tr("What the @ button in the reply bar starts as"));
    check(chat, writing, Prefs::UpArrowEdits, tr("Up arrow in an empty box edits your last message"));
    check(chat, writing, Prefs::ConfirmDelete, tr("Ask before deleting a message"), tr("Holding Shift skips it either way"));
    spin(chat, writing, Prefs::ComposeMaxLines, tr("Message box grows up to"), 1, 30, tr(" lines"));

    QGroupBox *reading = addGroup(chat, 0, tr("Reading"));
    check(chat, reading, Prefs::MarkReadOnView, tr("Mark channels read while viewing them"),
          tr("Off, a channel stays unread until you press Esc or use Mark as Read"));
    check(chat, reading, Prefs::HideBlocked, tr("Fold away messages from people I blocked"),
          tr("They show as a line saying how many, click it to read them"));

    QGroupBox *log = addGroup(chat, 0, tr("Deleted and Edited Messages"));
    check(chat, log, Prefs::KeepDeleted, tr("Show messages others delete, in red"),
          tr("They stay where they were, marked deleted, until Teamcord closes"));
    check(chat, log, Prefs::KeepEdits, tr("Show what edited messages said before"),
          tr("Earlier versions in grey above the current one, until Teamcord closes"));
    check(chat, log, Prefs::SaveMessageLog, tr("Also save them to the message log"),
          tr("A file kept between runs, see Tools > Message Log"));

    QGroupBox *away = addGroup(chat, 1, tr("Idle"));
    check(chat, away, Prefs::IdleDetection, tr("Show me as idle when I'm away"),
          tr("Only while your status is Online. Do Not Disturb and Invisible stay as they are"));
    spin(chat, away, Prefs::IdleMinutes, tr("Away after"), 1, 120, tr(" minutes"));

    QGroupBox *privacy = addGroup(chat, 1, tr("Typing"));
    check(chat, privacy, Prefs::SendTyping, tr("Let others see when I'm typing"));
    check(chat, privacy, Prefs::ShowTyping, tr("Show when others are typing"));

    QGroupBox *scrolling = addGroup(chat, 1, tr("Scrolling"));
    spin(chat, scrolling, Prefs::ScrollLines, tr("Mouse wheel scrolls"), 1, 20, tr(" lines"));
    check(chat, scrolling, Prefs::InvertScroll, tr("Invert the scroll wheel in chat"));

    Page &style = addPage(tr("Style"), QStringLiteral("smile"));
    QGroupBox *fonts = addGroup(style, 0, tr("Fonts"));
    fontFamily(style, fonts, Prefs::ChatFontFamily, tr("Chat font"));
    spin(style, fonts, Prefs::ChatFontSize, tr("Chat font size"), 6, 24, tr(" pt"), tr("View > Zoom In and Zoom Out change it too"));
    spin(style, fonts, Prefs::UiFontSize, tr("Interface font size"), 7, 16, tr(" pt"));
    note(fonts, tr("The interface font size applies after a restart."));
    QGroupBox *names = addGroup(style, 0, tr("Names"));
    check(style, names, Prefs::RoleColors, tr("Color names by their role"));
    check(style, names, Prefs::ShowActivities, tr("Show games and statuses in the member list"));
    QGroupBox *tree = addGroup(style, 1, tr("Channel List"));
    check(style, tree, Prefs::TreeBadges, tr("Show mention counts"));
    check(style, tree, Prefs::HideMutedChannels, tr("Hide muted channels"), tr("Unless something in them mentions you"));
    check(style, tree, Prefs::ShowVoiceUsers, tr("Show who's in voice channels"));
    check(style, tree, Prefs::ShowThreadsInTree, tr("Show joined threads under their channel"));
    QGroupBox *header = addGroup(style, 1, tr("Channel Header"));
    check(style, header, Prefs::ShowChannelTopic, tr("Show the channel topic"));

    Page &window = addPage(tr("Window"), QStringLiteral("window"));
    QGroupBox *tabsGroup = addGroup(window, 0, tr("Tabs"));
    check(window, tabsGroup, Prefs::TabCloseButtons, tr("Show close button on tabs"));
    check(window, tabsGroup, Prefs::MiddleClickClosesTab, tr("Middle click closes a tab"));
    check(window, tabsGroup, Prefs::HighlightActiveTab, tr("Extra highlighting on the active tab"));
    check(window, tabsGroup, Prefs::RestoreTabs, tr("Restore tabs from the previous session"));
    check(window, tabsGroup, Prefs::OpenInNewTab, tr("Open channels in a new tab"),
          tr("A click in the channel list opens a new tab, a middle click reuses the current one"));
    QGroupBox *win = addGroup(window, 1, tr("Window"));
    check(window, win, Prefs::ShowToolBar, tr("Show toolbar"));
    check(window, win, Prefs::ShowStatusBar, tr("Show status bar"));

    Page &notes = addPage(tr("Notifications"), QStringLiteral("bell"));
    QGroupBox *alerts = addGroup(notes, 0, tr("Mentions and DMs"));
    combo(notes, alerts, Prefs::DesktopNotifications, tr("Popup notifications"),
          { { tr("Never"), 0 }, { tr("When the window is in the background"), 1 }, { tr("Always"), 2 } });
    check(notes, alerts, Prefs::NotificationText, tr("Show the message in the popup"),
          tr("Off, a popup only says who and where"));
    check(notes, alerts, Prefs::FlashTaskbar, tr("Flash the taskbar"), tr("Only while the window is in the background"));
    check(notes, alerts, Prefs::BeepOnNotify, tr("Play the system sound"), tr("Only while the window is in the background"));
    note(alerts, tr("Popups need the tray icon. Muted channels never notify, muted servers only for mentions."));
    QGroupBox *trayGroup = addGroup(notes, 1, tr("System Tray"));
    check(notes, trayGroup, Prefs::ShowTrayIcon, tr("Show an icon in the system tray"),
          tr("A red dot on it while something mentions you"));
    check(notes, trayGroup, Prefs::MinimizeToTray, tr("Minimize to the tray"));
    check(notes, trayGroup, Prefs::CloseToTray, tr("Keep running in the tray when closed"),
          tr("File > Quit still quits"));

    Page &voice = addPage(tr("Voice"), QStringLiteral("headphones"));
#ifdef TEAMCORD_VOICE
    QGroupBox *devices = addGroup(voice, 0, tr("Devices"));
    QList<std::pair<QString, QVariant>> inputs { { tr("System default"), QString() }, { tr("None (listen only)"), QStringLiteral("off") } };
    for (const QAudioDevice &d : QMediaDevices::audioInputs())
        inputs.append({ d.description(), QString::fromUtf8(d.id()) });
    QList<std::pair<QString, QVariant>> outputs { { tr("System default"), QString() } };
    for (const QAudioDevice &d : QMediaDevices::audioOutputs())
        outputs.append({ d.description(), QString::fromUtf8(d.id()) });
    combo(voice, devices, Prefs::VoiceInputDevice, tr("Microphone"), inputs);
    combo(voice, devices, Prefs::VoiceOutputDevice, tr("Speakers"), outputs);
    QGroupBox *activity = addGroup(voice, 0, tr("Voice Activity"));
    spin(voice, activity, Prefs::VoiceThreshold, tr("Talking when louder than"), -90, 0, tr(" dB"));
    note(activity, tr("Lower picks up quieter speech, and more background noise. -50 suits most microphones. "
                             "Changes apply from the next call."));
#else
    QGroupBox *none = addGroup(voice, 0, tr("Voice"));
    note(none, tr("This build of Teamcord has no voice support. Build it with TEAMCORD_VOICE on to join calls."));
#endif

    Page &net = addPage(tr("Network"), QStringLiteral("inbox"));
    QGroupBox *proxy = addGroup(net, 0, tr("Proxy"));
    combo(net, proxy, Prefs::ProxyMode, tr("Connect through"),
          { { tr("No proxy"), 0 }, { tr("The system's proxy"), 1 }, { tr("HTTP proxy"), 2 }, { tr("SOCKS5 proxy"), 3 } });
    line(net, proxy, Prefs::ProxyHost, tr("Host"), tr("127.0.0.1"));
    spin(net, proxy, Prefs::ProxyPort, tr("Port"), 1, 65535);
    note(proxy, tr("Used for new connections. The gateway picks it up the next time it reconnects."));

    QGroupBox *data = addGroup(net, 0, tr("Data"));
    check(net, data, Prefs::GatewayCompression, tr("Compress what Discord sends"),
          tr("Much less to download when connecting, a little more work for the processor. From the next connection"));
    check(net, data, Prefs::LoadAvatars, tr("Load avatars and server icons"), tr("Off, they're colored letters and never downloaded"));
    spin(net, data, Prefs::HistoryPageSize, tr("Messages per page"), 10, 100, {},
         tr("How many come in when a channel opens or you load more"));

    QGroupBox *storage = addGroup(net, 1, tr("Image Cache"));
    spin(net, storage, Prefs::ImageMemoryMB, tr("In memory, up to"), 8, 1024, tr(" MB"));
    spin(net, storage, Prefs::ImageDiskMB, tr("On disk, up to"), 20, 5000, tr(" MB"));
    auto *usage = new QLabel(storage);
    usage->setFont(theme::smallFont());
    auto *clear = new QPushButton(tr("Clear Image Cache"), storage);
    const auto showUsage = [usage] {
        const ImageCache *images = avatars::imageCache();
        usage->setText(images ? tr("%1 on disk now").arg(QLocale().formattedDataSize(images->diskUsage(), 1, QLocale::DataSizeTraditionalFormat))
                              : QString());
    };
    showUsage();
    connect(clear, &QPushButton::clicked, this, [showUsage] {
        if (ImageCache *images = avatars::imageCache())
            images->clear();
        showUsage();
    });
    static_cast<QFormLayout *>(storage->layout())->addRow(clear, usage);

    for (Page &p : pages)
        for (QVBoxLayout *col : p.columns)
            col->addStretch(1);
}

void PreferencesDialog::apply()
{
    for (auto it = read.cbegin(); it != read.cend(); ++it)
        Prefs::instance().set(Prefs::Key(it.key()), it.value()());
}

void PreferencesDialog::restoreDefaults()
{
    const int index = stack->currentIndex();
    if (index < 0 || index >= int(pages.size()))
        return;
    for (Prefs::Key key : std::as_const(std::next(pages.begin(), index)->keys))
        if (const auto w = write.value(key))
            w(Prefs::defaultValue(key));
}

} // namespace tc
