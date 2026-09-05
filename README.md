# Teamcord

A small, native Discord client with a traditional desktop UI: menus, toolbars, tabs, a channel tree,
dense text-first chat. Qt 6 Widgets and C++20, no web views.

Status: early. The UI is in place, the Discord connection is not written yet.

## Building (Windows)

Needs Visual Studio 2026 (MSVC) and Qt 6.5+ (msvc kit).

```sh
cmake -S . -B build -G "Visual Studio 18 2026" -A x64 -DCMAKE_PREFIX_PATH=C:/Qt/6.11.2/msvc2022_64
cmake --build build --config Debug
```

The build runs `windeployqt` afterwards, so `build/Debug/teamcord.exe` runs as is.

## Dev flags

- `--screenshot out.png` renders the window to a png and exits
- `--size 1280x800` window size
- `--gallery` shows every standard control, for checking the theme

## License

GPL-3.0. See `LICENSE`.
