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
