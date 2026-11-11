#pragma once

#include <QObject>
#include <QVariant>

namespace tc {

// the user's preferences, kept with QSettings under "prefs/". read anywhere (they're cached, so
// paint code can ask), changed by the preferences dialog, and changed() lets views redo themselves
class Prefs : public QObject
{
    Q_OBJECT
public:
    enum Key {
        // chat display
        ShowImages,         // attachment thumbnails inline, else file rows
        ShowEmbeds,         // link previews
        ShowChatAvatars,
        CustomEmojiImages,  // else :name:
        JumboEmoji,         // emoji-only messages drawn big
        ExtraSpacing,       // px between messages
        Clock24h,
        ShowSeconds,
        DayDividers,
        UnreadDivider,      // a "new" line above the first message you hadn't read
        // tabs and window
        TabCloseButtons,
        MiddleClickClosesTab,
        HighlightActiveTab,
        RestoreTabs,
        OpenInNewTab,       // a click in the channel list opens a tab, middle click replaces
        ShowStatusBar,
        ShowToolBar,
        FlashTaskbar,       // mentions and dms while the window is in the background
        // chat behavior
        CtrlEnterSends,     // enter makes a new line then
        SendTyping,         // others see us typing
        ShowTyping,
        MarkReadOnView,     // the channel on screen counts as read, else only esc does
        ReplyMention,       // replies ping the author unless turned off for one
        ConfirmDelete,
        UpArrowEdits,
        ComposeMaxLines,
        ScrollLines,        // per wheel step in chat
        InvertScroll,
        OpenImagesInViewer, // pictures open in our own window, else the browser
        AnimateEmoji,       // 0 never, 1 while the window is active, 2 always
        HideBlocked,        // blocked people's messages fold into "n blocked messages"
        KeepDeleted,        // others' deleted messages stay, marked, until teamcord closes
        KeepEdits,          // and what their edited ones said before
        SaveMessageLog,     // both also go to the permanent log on disk
        ChatLogging,        // every message, as plain text files per channel
        ChatLogFolder,      // where, empty for Documents/Teamcord Logs
        // style
        ChatFontFamily,     // empty for the interface font
        ChatFontSize,       // points, view > zoom moves it
        UiFontSize,         // points, after a restart
        RoleColors,         // names in their role's color
        TreeBadges,         // mention counts in the channel list
        HideMutedChannels,
        ShowVoiceUsers,
        Theme,              // "dark" or "light", takes a restart
        ThemeFile,          // a json file of colours on top, empty for none
        ShowThreadsInTree,
        ShowChannelTopic,
        ShowActivities,     // games and custom statuses in the member list
        // notifications
        ShowTrayIcon,
        MinimizeToTray,
        CloseToTray,
        DesktopNotifications, // 0 never, 1 while the window is in the background, 2 always
        NotificationText,   // the message in the popup, else only who and where
        BeepOnNotify,
        NotifySound,        // empty or "tone" for the built-in one, "none", or a wav file
        HighlightWords,     // comma separated: messages with any of them count as mentioning us
        // network and storage
        GatewayCompression, // zlib-stream, from the next connection
        ProxyMode,          // 0 none, 1 the system's, 2 http, 3 socks5
        ProxyHost,
        ProxyPort,
        LoadAvatars,        // avatars and server icons, else letters
        ImageMemoryMB,
        ImageDiskMB,
        HistoryPageSize,    // messages per page, discord allows up to 100
        // presence
        IdleDetection,      // idle after a while without input
        IdleMinutes,
        // voice
        VoiceInputDevice,   // device ids, empty for the system's default
        VoiceOutputDevice,
        VoiceThreshold,     // dB: louder than this counts as talking
        VoiceMuted,         // kept between calls, like discord
        VoiceDeafened,
        PushToTalk,         // talk only while a key is held, else on voice activity
        PushToTalkKey,      // the qt key, for showing it and for other systems
        PushToTalkNative,   // its windows virtual key code, read even while another app has focus
        PushToTalkRelease,  // ms the microphone stays open after letting go
        NoiseSuppression,   // the microphone through rnnoise: keyboards, fans and the like taken out
        CallSounds,         // joining, leaving, people coming and going, muting: a little sound
        RingForCalls,       // incoming calls ring until answered
        SoundboardSounds,   // play the soundboard sounds people play in the call
        SoundVolume,        // percent, for both
        VoiceCamera,        // a camera's id, empty for the system's default
        AutoOpenVideo,      // the call video window opens when someone turns their camera on
        ShareCursor,        // the mouse pointer drawn into a shared screen or window
        MuteHotkey,         // key sequences, portable text, empty for none. global on windows
        DeafenHotkey,

        KeyCount
    };
    Q_ENUM(Key)

    static Prefs &instance();

    QVariant value(Key k) const { return values.value(k); }
    bool flag(Key k) const { return values.value(k).toBool(); }
    int number(Key k) const { return values.value(k).toInt(); }
    QString text(Key k) const { return values.value(k).toString(); }
    static QVariant defaultValue(Key k);

    // saved straight away, changed() only when it really changed
    void set(Key k, const QVariant &v);

signals:
    void changed(tc::Prefs::Key key);

private:
    Prefs();
    QList<QVariant> values;
};

// shorthand for the common case
inline bool pref(Prefs::Key k) { return Prefs::instance().flag(k); }
inline int prefInt(Prefs::Key k) { return Prefs::instance().number(k); }

} // namespace tc
