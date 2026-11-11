#include "model/Prefs.h"

#include <QMetaEnum>
#include <QSettings>

namespace tc {

namespace {

QString settingsKey(Prefs::Key k)
{
    // the enum name is the key on disk, so renaming one forgets it
    return QStringLiteral("prefs/") + QString::fromLatin1(QMetaEnum::fromType<Prefs::Key>().valueToKey(k));
}

} // namespace

Prefs &Prefs::instance()
{
    static Prefs prefs;
    return prefs;
}

QVariant Prefs::defaultValue(Key k)
{
    switch (k) {
    case ShowImages: return true;
    case ShowEmbeds: return true;
    case ShowChatAvatars: return true;
    case CustomEmojiImages: return true;
    case JumboEmoji: return true;
    case ExtraSpacing: return 0;
    case Clock24h: return true;
    case ShowSeconds: return false;
    case DayDividers: return true;
    case UnreadDivider: return true;
    case TabCloseButtons: return true;
    case MiddleClickClosesTab: return true;
    case HighlightActiveTab: return false;
    case RestoreTabs: return true;
    case OpenInNewTab: return false;
    case ShowStatusBar: return true;
    case ShowToolBar: return true;
    case FlashTaskbar: return true;
    case CtrlEnterSends: return false;
    case SendTyping: return true;
    case ShowTyping: return true;
    case MarkReadOnView: return true;
    case ReplyMention: return true;
    case ConfirmDelete: return true;
    case UpArrowEdits: return true;
    case ComposeMaxLines: return 8;
    case ScrollLines: return 3;
    case InvertScroll: return false;
    case OpenImagesInViewer: return true;
    case AnimateEmoji: return 1;
    case HideBlocked: return true;
    case ChatLogging: return false;
    case ChatLogFolder: return QString();
    case KeepDeleted: return true;
    case KeepEdits: return true;
    case SaveMessageLog: return true;
    case ChatFontFamily: return QString();
    case ChatFontSize: return 9;
    case UiFontSize: return 9;
    case RoleColors: return true;
    case TreeBadges: return true;
    case HideMutedChannels: return false;
    case ShowVoiceUsers: return true;
    case Theme: return QStringLiteral("dark");
    case ThemeFile: return QString();
    case ShowThreadsInTree: return true;
    case ShowChannelTopic: return true;
    case ShowActivities: return true;
    case ShowTrayIcon: return false;
    case MinimizeToTray: return false;
    case CloseToTray: return false;
    case DesktopNotifications: return 1;
    case NotificationText: return true;
    case BeepOnNotify: return false;
    case NotifySound: return QString();
    case HighlightWords: return QString();
    case GatewayCompression: return true;
    case ProxyMode: return 0;
    case ProxyHost: return QString();
    case ProxyPort: return 1080;
    case LoadAvatars: return true;
    case ImageMemoryMB: return 24;
    case ImageDiskMB: return 200;
    case HistoryPageSize: return 50;
    case IdleDetection: return true;
    case IdleMinutes: return 10;
    case VoiceInputDevice: return QString();
    case VoiceOutputDevice: return QString();
    case VoiceThreshold: return -50;
    case VoiceMuted: return false;
    case VoiceDeafened: return false;
    case PushToTalk: return false;
    case PushToTalkKey: return 0;
    case PushToTalkNative: return 0;
    case PushToTalkRelease: return 200;
    case NoiseSuppression: return true;
    case CallSounds: return true;
    case RingForCalls: return true;
    case SoundboardSounds: return true;
    case SoundVolume: return 50;
    case VoiceCamera: return QString();
    case AutoOpenVideo: return true;
    case ShareCursor: return true;
    case MuteHotkey: return QString();
    case DeafenHotkey: return QString();
    case KeyCount: break;
    }
    return {};
}

Prefs::Prefs()
{
    QSettings s;
    values.reserve(KeyCount);
    for (int k = 0; k < KeyCount; ++k) {
        const QVariant def = defaultValue(Key(k));
        QVariant v = s.value(settingsKey(Key(k)), def);
        // what's on disk comes back as text, give it the default's type again
        if (def.isValid() && v.metaType() != def.metaType())
            v.convert(def.metaType());
        values << v;
    }
}

void Prefs::set(Key k, const QVariant &v)
{
    QVariant typed = v;
    const QVariant def = defaultValue(k);
    if (def.isValid() && typed.metaType() != def.metaType())
        typed.convert(def.metaType());
    if (values.at(k) == typed)
        return;
    values[k] = typed;
    QSettings().setValue(settingsKey(k), typed);
    emit changed(k);
}

} // namespace tc
