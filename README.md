# Teamcord

A small, native Discord client with a traditional desktop UI: menus, toolbars, tabs, a channel tree,
dense text-first chat. Qt 6 Widgets and C++20, no web views, light on memory.

## What it does

- Servers, folders, channels, threads and forum posts in one tree, DMs and group DMs, a friends list
- Tabs with back and forward, a quick switcher (Ctrl+K), an unread inbox, keyboard navigation for all of it
- Chat with replies, edits, reactions, custom and animated emoji, stickers, spoilers, embeds, image and file
  attachments, uploads, text selection, and blocked people's messages folded away
- Search, pinned messages, recent mentions, jumping to any message
- Member lists, user cards, statuses with idle detection
- Muting, notification levels, invites, leaving servers
- Tray icon, desktop notifications, taskbar flashing
- A long Preferences dialog (Tools > Preferences) for how all of it looks and behaves

Voice channels and DM calls, end to end encrypted like Discord's own: push to talk, per person volume,
global mute and deafen keys. Watching other people's Go Live streams, and going live with a screen or a
window (H.264). No camera yet.

Teamcord logs in with your own account. Discord doesn't allow third-party clients, so using one is at your
own risk.

## Building

Needs CMake 3.21+, a C++20 compiler and Qt 6.5+ with the Svg, WebSockets and Multimedia modules (and
Multimedia Widgets for streams). QtKeychain and
curl-impersonate are fetched by CMake. For calls, the first configure also downloads and builds opus and
libdave (Discord's call encryption, with mlspp, and BoringSSL on Windows or the system's OpenSSL 3 on
Linux) and fetches RNNoise for noise suppression, which takes a while once. `-DTEAMCORD_VOICE=OFF` builds without calls and skips that.

Windows (Visual Studio 2026, Qt msvc kit):

```sh
cmake -S . -B build -G "Visual Studio 18 2026" -A x64 -DCMAKE_PREFIX_PATH=C:/Qt/6.12.0/msvc2022_64
cmake --build build --config Release
```

The build runs `windeployqt` afterwards, so `build/Release/teamcord.exe` runs as is.

Linux (x86_64 or arm64), with your distribution's Qt 6 and libsecret development packages. Streams
need ffmpeg's libavcodec too (`libavcodec-dev` on Debian and Ubuntu, `ffmpeg-devel` on Fedora); without
it everything else still builds. Windows uses its own H.264 decoder and encoder.

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Release
cmake --build build
```

## Logging in

Teamcord asks for a token on first start and keeps it in the system's credential store (Credential
Manager on Windows, the Secret Service on Linux). Setting `TEAMCORD_TOKEN` uses that instead.

## Dev flags

- `--screenshot out.png` renders the window to a png and exits
- `--size 1280x800` window size
- `--gallery` shows every standard control, for checking the theme

## License

GPL-3.0, see `LICENSE`. The libraries and data it ships with are listed, with their licenses, under
Help > Third-Party Licenses and in `resources/licenses`.
