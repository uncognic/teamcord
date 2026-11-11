#include "ui/GlobalHotkeys.h"

#include <QCoreApplication>
#include <QShortcut>
#include <QWidget>

#ifdef Q_OS_WIN
#include <windows.h>
#endif

namespace tc {

namespace {

#ifdef Q_OS_WIN
// the windows virtual key for a qt key, 0 when there's none
UINT virtualKey(int key, bool keypad)
{
    if (keypad && key >= Qt::Key_0 && key <= Qt::Key_9)
        return VK_NUMPAD0 + UINT(key - Qt::Key_0);
    if ((key >= Qt::Key_A && key <= Qt::Key_Z) || (key >= Qt::Key_0 && key <= Qt::Key_9))
        return UINT(key); // the same as ascii
    if (key >= Qt::Key_F1 && key <= Qt::Key_F24)
        return VK_F1 + UINT(key - Qt::Key_F1);
    switch (key) {
    case Qt::Key_Space: return VK_SPACE;
    case Qt::Key_Tab: return VK_TAB;
    case Qt::Key_Backspace: return VK_BACK;
    case Qt::Key_Return: return VK_RETURN;
    case Qt::Key_Enter: return VK_RETURN;
    case Qt::Key_Escape: return VK_ESCAPE;
    case Qt::Key_Insert: return VK_INSERT;
    case Qt::Key_Delete: return VK_DELETE;
    case Qt::Key_Home: return VK_HOME;
    case Qt::Key_End: return VK_END;
    case Qt::Key_PageUp: return VK_PRIOR;
    case Qt::Key_PageDown: return VK_NEXT;
    case Qt::Key_Left: return VK_LEFT;
    case Qt::Key_Right: return VK_RIGHT;
    case Qt::Key_Up: return VK_UP;
    case Qt::Key_Down: return VK_DOWN;
    case Qt::Key_Pause: return VK_PAUSE;
    case Qt::Key_ScrollLock: return VK_SCROLL;
    case Qt::Key_Print: return VK_SNAPSHOT;
    case Qt::Key_NumLock: return VK_NUMLOCK;
    case Qt::Key_Asterisk: return keypad ? VK_MULTIPLY : 0;
    case Qt::Key_Plus: return keypad ? VK_ADD : VK_OEM_PLUS;
    case Qt::Key_Minus: return keypad ? VK_SUBTRACT : VK_OEM_MINUS;
    case Qt::Key_Slash: return keypad ? VK_DIVIDE : 0;
    case Qt::Key_VolumeMute: return VK_VOLUME_MUTE;
    case Qt::Key_VolumeDown: return VK_VOLUME_DOWN;
    case Qt::Key_VolumeUp: return VK_VOLUME_UP;
    case Qt::Key_MediaPlay: return VK_MEDIA_PLAY_PAUSE;
    case Qt::Key_MediaTogglePlayPause: return VK_MEDIA_PLAY_PAUSE;
    case Qt::Key_MediaStop: return VK_MEDIA_STOP;
    case Qt::Key_MediaNext: return VK_MEDIA_NEXT_TRACK;
    case Qt::Key_MediaPrevious: return VK_MEDIA_PREV_TRACK;
    default: break;
    }
    // punctuation: whichever key types it on this keyboard layout
    if (key > 0x20 && key < 0x10000) {
        const SHORT scan = VkKeyScanW(wchar_t(QChar(key).toLower().unicode()));
        if (scan != -1)
            return UINT(scan & 0xff);
    }
    return 0;
}
#endif

} // namespace

GlobalHotkeys::GlobalHotkeys(QWidget *w)
    : QObject(w), window(w)
{
    QCoreApplication::instance()->installNativeEventFilter(this);
}

GlobalHotkeys::~GlobalHotkeys()
{
    QCoreApplication::instance()->removeNativeEventFilter(this);
    for (auto it = registered.cbegin(); it != registered.cend(); ++it)
        if (it.value()) {
#ifdef Q_OS_WIN
            UnregisterHotKey(reinterpret_cast<HWND>(window->winId()), it.key());
#endif
        }
}

void GlobalHotkeys::unset(int id)
{
    delete local.take(id);
    if (registered.take(id)) {
#ifdef Q_OS_WIN
        UnregisterHotKey(reinterpret_cast<HWND>(window->winId()), id);
#endif
    }
}

bool GlobalHotkeys::set(int id, const QKeySequence &keys)
{
    unset(id);
    if (keys.isEmpty())
        return true;
#ifdef Q_OS_WIN
    const QKeyCombination combo = keys[0];
    const Qt::KeyboardModifiers mods = combo.keyboardModifiers();
    const UINT vk = virtualKey(int(combo.key()), mods & Qt::KeypadModifier);
    UINT winMods = MOD_NOREPEAT;
    if (mods & Qt::ControlModifier)
        winMods |= MOD_CONTROL;
    if (mods & Qt::ShiftModifier)
        winMods |= MOD_SHIFT;
    if (mods & Qt::AltModifier)
        winMods |= MOD_ALT;
    if (mods & Qt::MetaModifier)
        winMods |= MOD_WIN;
    if (vk && RegisterHotKey(reinterpret_cast<HWND>(window->winId()), id, winMods, vk)) {
        registered.insert(id, true);
        return true;
    }
    qWarning("hotkeys: couldn't register %s, it only works inside teamcord", qPrintable(keys.toString()));
#endif
    // inside our own windows at least
    auto *s = new QShortcut(keys, window);
    s->setContext(Qt::ApplicationShortcut);
    connect(s, &QShortcut::activated, this, [this, id] { emit activated(id); });
    local.insert(id, s);
#ifdef Q_OS_WIN
    return false;
#else
    return true;
#endif
}

bool GlobalHotkeys::nativeEventFilter(const QByteArray &eventType, void *message, qintptr *)
{
#ifdef Q_OS_WIN
    if (eventType == "windows_generic_MSG" || eventType == "windows_dispatcher_MSG") {
        const MSG *msg = static_cast<const MSG *>(message);
        if (msg->message == WM_HOTKEY && registered.value(int(msg->wParam))) {
            emit activated(int(msg->wParam));
            return true;
        }
    }
#else
    Q_UNUSED(eventType);
    Q_UNUSED(message);
#endif
    return false;
}

} // namespace tc
