#include "ui/Theme.h"

#include "model/Prefs.h"

#include <QApplication>
#include <QFile>
#include <QJsonDocument>
#include <QJsonObject>
#include <QPalette>
#include <QStyleFactory>

namespace tc::theme {

namespace {

Colors darkColors()
{
    // flat neutral grays, no tints
    return Colors {
        .window = QColor(0x3a, 0x3a, 0x3a),
        .sidebar = QColor(0x2e, 0x2e, 0x2e),
        .chatBg = QColor(0x28, 0x28, 0x28),
        .chatHover = QColor(0x2f, 0x2f, 0x2f),
        .headerBg = QColor(0x34, 0x34, 0x34),
        .sectionBg = QColor(0x42, 0x42, 0x42),
        .border = QColor(0x1a, 0x1a, 0x1a),
        .text = QColor(0xdc, 0xdc, 0xdc),
        .textDim = QColor(0x9a, 0x9a, 0x9a),
        .textMuted = QColor(0x68, 0x68, 0x68),
        .textBright = QColor(0xff, 0xff, 0xff),
        .highlight = QColor(0xc8, 0xc8, 0xc8),
        .highlightText = QColor(0x10, 0x10, 0x10),
        .link = QColor(0x6c, 0xb4, 0xee),
        .mentionText = QColor(0xc6, 0xd8, 0xff),
        .mentionBg = QColor(0x3a, 0x4a, 0x66),
        .mentionRowBg = QColor(0x33, 0x30, 0x26),
        .mentionBar = QColor(0xd8, 0xa8, 0x3a),
        .embedBg = QColor(0x30, 0x30, 0x30),
        .codeBg = QColor(0x1c, 0x1c, 0x1c),
        .badgeBg = QColor(0x55, 0x55, 0x55),
        .badgeMention = QColor(0xc0, 0x38, 0x38),
        .online = QColor(0x43, 0xb5, 0x4a),
        .idle = QColor(0xe0, 0xa8, 0x30),
        .dnd = QColor(0xd8, 0x40, 0x40),
        .offline = QColor(0x70, 0x70, 0x70),
        .channelText = QColor(0xb4, 0xb4, 0xb4),
        .rowHover = QColor(0x38, 0x38, 0x38),
    };
}

Colors lightColors()
{
    // the same flat look, light: classic desktop grays, white to write on
    return Colors {
        .window = QColor(0xe8, 0xe8, 0xe8),
        .sidebar = QColor(0xf3, 0xf3, 0xf3),
        .chatBg = QColor(0xff, 0xff, 0xff),
        .chatHover = QColor(0xf3, 0xf3, 0xf3),
        .headerBg = QColor(0xe2, 0xe2, 0xe2),
        .sectionBg = QColor(0xd8, 0xd8, 0xd8),
        .border = QColor(0xb4, 0xb4, 0xb4),
        .text = QColor(0x1e, 0x1e, 0x1e),
        .textDim = QColor(0x55, 0x55, 0x55),
        .textMuted = QColor(0x8c, 0x8c, 0x8c),
        .textBright = QColor(0x00, 0x00, 0x00),
        .highlight = QColor(0x3d, 0x6f, 0xb4),
        .highlightText = QColor(0xff, 0xff, 0xff),
        .link = QColor(0x1a, 0x5f, 0xb4),
        .mentionText = QColor(0x1d, 0x3f, 0x7a),
        .mentionBg = QColor(0xd6, 0xe3, 0xfa),
        .mentionRowBg = QColor(0xfb, 0xf3, 0xdc),
        .mentionBar = QColor(0xd8, 0xa8, 0x3a),
        .embedBg = QColor(0xf2, 0xf2, 0xf2),
        .codeBg = QColor(0xee, 0xee, 0xee),
        .badgeBg = QColor(0x9a, 0x9a, 0x9a),
        .badgeMention = QColor(0xc0, 0x38, 0x38),
        .online = QColor(0x2e, 0x9a, 0x37),
        .idle = QColor(0xc8, 0x8a, 0x18),
        .dnd = QColor(0xc8, 0x32, 0x32),
        .offline = QColor(0x8a, 0x8a, 0x8a),
        .channelText = QColor(0x44, 0x44, 0x44),
        .rowHover = QColor(0xe4, 0xe4, 0xe4),
    };
}

// every colour by the name it has in a theme file
const QList<std::pair<const char *, QColor Colors::*>> &fields()
{
    static const QList<std::pair<const char *, QColor Colors::*>> f {
        { "window", &Colors::window },           { "sidebar", &Colors::sidebar },
        { "chatBg", &Colors::chatBg },           { "chatHover", &Colors::chatHover },
        { "headerBg", &Colors::headerBg },       { "sectionBg", &Colors::sectionBg },
        { "border", &Colors::border },           { "text", &Colors::text },
        { "textDim", &Colors::textDim },         { "textMuted", &Colors::textMuted },
        { "textBright", &Colors::textBright },   { "highlight", &Colors::highlight },
        { "highlightText", &Colors::highlightText }, { "link", &Colors::link },
        { "mentionText", &Colors::mentionText }, { "mentionBg", &Colors::mentionBg },
        { "mentionRowBg", &Colors::mentionRowBg }, { "mentionBar", &Colors::mentionBar },
        { "embedBg", &Colors::embedBg },         { "codeBg", &Colors::codeBg },
        { "badgeBg", &Colors::badgeBg },         { "badgeMention", &Colors::badgeMention },
        { "online", &Colors::online },           { "idle", &Colors::idle },
        { "dnd", &Colors::dnd },                 { "offline", &Colors::offline },
        { "channelText", &Colors::channelText }, { "rowHover", &Colors::rowHover },
    };
    return f;
}

// t of the way from a to b
QColor mix(const QColor &a, const QColor &b, double t)
{
    return QColor::fromRgbF(float(a.redF() + (b.redF() - a.redF()) * t), float(a.greenF() + (b.greenF() - a.greenF()) * t),
                            float(a.blueF() + (b.blueF() - a.blueF()) * t));
}

} // namespace

Colors base(const QString &name)
{
    return name == QLatin1String("light") ? lightColors() : darkColors();
}

QByteArray toJson(const Colors &c)
{
    QJsonObject o;
    for (const auto &[name, member] : fields())
        o.insert(QLatin1String(name), (c.*member).name());
    return QJsonDocument(o).toJson(QJsonDocument::Indented);
}

const Colors &colors()
{
    // read once: a new theme takes a restart
    static const Colors c = [] {
        Colors out = base(Prefs::instance().value(Prefs::Theme).toString());
        // a file on top: "base" picks dark or light, the rest names colours to change
        const QString path = Prefs::instance().value(Prefs::ThemeFile).toString().trimmed();
        QFile f(path);
        if (!path.isEmpty() && f.open(QIODevice::ReadOnly)) {
            const QJsonObject o = QJsonDocument::fromJson(f.readAll()).object();
            if (o.contains(QStringLiteral("base")))
                out = base(o.value(QStringLiteral("base")).toString());
            for (const auto &[name, member] : fields()) {
                const QColor col(o.value(QLatin1String(name)).toString());
                if (col.isValid())
                    out.*member = col;
            }
        }
        return out;
    }();
    return c;
}

QFont uiFont()
{
    QFont f(QStringLiteral("Arial"));
    f.setPointSizeF(qBound(7, prefInt(Prefs::UiFontSize), 16));
    f.setStyleHint(QFont::SansSerif);
    return f;
}

QFont chatFont()
{
    QFont f = uiFont();
    const QString family = Prefs::instance().text(Prefs::ChatFontFamily);
    if (!family.isEmpty())
        f.setFamily(family);
    f.setPointSizeF(qBound(6, prefInt(Prefs::ChatFontSize), 24));
    return f;
}

QFont monoFont()
{
    QFont f(QStringLiteral("Consolas"));
    f.setPointSizeF(9);
    f.setStyleHint(QFont::Monospace);
    return f;
}

QFont smallFont()
{
    QFont f = uiFont();
    f.setPointSizeF(f.pointSizeF() - 1);
    return f;
}

// flat replacements for everything fusion draws with bevels and gradients
static QString controlsStyleSheet()
{
    const Colors &c = colors();
    const QString button = mix(c.window, c.text, 0.05).name();
    const QString buttonHover = mix(c.window, c.text, 0.10).name();
    const QString edge = mix(c.window, c.text, 0.17).name();

    return QStringLiteral(R"(
QPushButton { background: %1; color: %4; border: 1px solid %3; padding: 3px 12px; min-width: 56px; }
QPushButton:hover { background: %2; border-color: %7; }
QPushButton:pressed, QPushButton:checked { background: %5; }
QPushButton:default { border-color: %11; }
QPushButton:disabled { color: %6; background: %5; }
QPushButton::menu-indicator { image: url(:/ui/arrow-down.svg); width: 8px; height: 8px;
    subcontrol-origin: padding; subcontrol-position: right center; right: 4px; }

QComboBox { background: %1; color: %4; border: 1px solid %3; padding: 1px 18px 1px 4px; min-height: 16px; }
QComboBox:hover { background: %2; border-color: %7; }
QComboBox:editable { background: %5; }
QComboBox::drop-down { subcontrol-origin: padding; subcontrol-position: center right; width: 16px; border: none; }
QComboBox::down-arrow { image: url(:/ui/arrow-down.svg); width: 8px; height: 8px; }
QComboBox QAbstractItemView { background: %8; border: 1px solid %3; outline: 0;
    selection-background-color: %9; selection-color: %10; }

QCheckBox, QRadioButton { spacing: 5px; }
QCheckBox::indicator, QMenu::indicator:non-exclusive { width: 11px; height: 11px; border: 1px solid %7; background: %5; }
QCheckBox::indicator:hover { border-color: %12; }
QCheckBox::indicator:checked, QMenu::indicator:non-exclusive:checked { image: url(:/ui/check.svg); }
QCheckBox::indicator:disabled { border-color: %3; }
QRadioButton::indicator, QMenu::indicator:exclusive { width: 11px; height: 11px; border: 1px solid %7; border-radius: 6px; background: %5; }
QRadioButton::indicator:hover { border-color: %12; }
QRadioButton::indicator:checked, QMenu::indicator:exclusive:checked { image: url(:/ui/radio.svg); }

QSpinBox, QDoubleSpinBox, QDateTimeEdit { background: %5; color: %4; border: 1px solid %3; padding: 1px 2px; min-height: 16px; }
QSpinBox::up-button, QDoubleSpinBox::up-button, QDateTimeEdit::up-button { subcontrol-origin: border; subcontrol-position: top right;
    width: 14px; border: none; border-left: 1px solid %3; background: %1; }
QSpinBox::down-button, QDoubleSpinBox::down-button, QDateTimeEdit::down-button { subcontrol-origin: border; subcontrol-position: bottom right;
    width: 14px; border: none; border-left: 1px solid %3; background: %1; }
QSpinBox::up-button:hover, QSpinBox::down-button:hover, QDoubleSpinBox::up-button:hover, QDoubleSpinBox::down-button:hover { background: %2; }
QSpinBox::up-arrow, QDoubleSpinBox::up-arrow, QDateTimeEdit::up-arrow { image: url(:/ui/arrow-up.svg); width: 7px; height: 7px; }
QSpinBox::down-arrow, QDoubleSpinBox::down-arrow, QDateTimeEdit::down-arrow { image: url(:/ui/arrow-down.svg); width: 7px; height: 7px; }

QSlider::groove:horizontal { height: 4px; background: %5; border: 1px solid %3; }
QSlider::sub-page:horizontal { background: %13; border: 1px solid %3; }
QSlider::handle:horizontal { width: 8px; margin: -6px 0; background: %14; border: 1px solid %3; }
QSlider::handle:horizontal:hover { background: %15; }
QSlider::groove:vertical { width: 4px; background: %5; border: 1px solid %3; }
QSlider::handle:vertical { height: 8px; margin: 0 -6px; background: %14; border: 1px solid %3; }

QProgressBar { background: %5; border: 1px solid %3; text-align: center; color: %4; max-height: 14px; }
QProgressBar::chunk { background: %16; }

QGroupBox { border: 1px solid %7; margin-top: 7px; padding-top: 3px; }
QGroupBox::title { subcontrol-origin: margin; subcontrol-position: top left; left: 7px; padding: 0 3px; color: %4; }

QTabWidget::pane { border: 1px solid %3; top: -1px; background: %8; }
QHeaderView::section { background: %8; color: %4; border: none; border-right: 1px solid %3; border-bottom: 1px solid %3; padding: 2px 5px; }
QTableView, QTableWidget { gridline-color: %3; background: %5; border: 1px solid %3; }

QDialog, QMessageBox { background: %8; }
QDialogButtonBox QPushButton { min-width: 64px; }
)")
        .arg(button, buttonHover, c.border.name(), c.text.name(), c.chatBg.name(), c.textMuted.name(), edge,
             c.window.name(), c.highlight.name())
        .arg(c.highlightText.name(), mix(c.window, c.text, 0.32).name(), mix(c.window, c.text, 0.28).name(),
             mix(c.link, c.textMuted, 0.45).name(), mix(c.window, c.text, 0.47).name(), mix(c.window, c.text, 0.6).name(),
             mix(c.online, c.textMuted, 0.4).name());
}

void apply(QApplication &app)
{
    app.setStyle(QStyleFactory::create(QStringLiteral("Fusion")));
    app.setFont(uiFont());

    const Colors &c = colors();
    QPalette p;
    p.setColor(QPalette::Window, c.window);
    p.setColor(QPalette::WindowText, c.text);
    p.setColor(QPalette::Base, c.chatBg);
    p.setColor(QPalette::AlternateBase, c.sidebar);
    p.setColor(QPalette::Button, c.window);
    p.setColor(QPalette::ButtonText, c.text);
    p.setColor(QPalette::Text, c.text);
    p.setColor(QPalette::BrightText, c.textBright);
    p.setColor(QPalette::PlaceholderText, c.textMuted);
    p.setColor(QPalette::Highlight, c.highlight);
    p.setColor(QPalette::HighlightedText, c.highlightText);
    p.setColor(QPalette::Link, c.link);
    p.setColor(QPalette::ToolTipBase, c.window);
    p.setColor(QPalette::ToolTipText, c.text);
    p.setColor(QPalette::Light, c.window.lighter(130));
    p.setColor(QPalette::Midlight, c.window.lighter(115));
    p.setColor(QPalette::Mid, c.window.darker(130));
    p.setColor(QPalette::Dark, c.border);
    p.setColor(QPalette::Shadow, Qt::black);
    p.setColor(QPalette::Disabled, QPalette::Text, c.textMuted);
    p.setColor(QPalette::Disabled, QPalette::WindowText, c.textMuted);
    p.setColor(QPalette::Disabled, QPalette::ButtonText, c.textMuted);
    app.setPalette(p);

    const auto hex = [](const QColor &col) { return col.name(); };

    // everything square, 1px borders, tight padding
    app.setStyleSheet(QStringLiteral(R"(
QToolTip { color: %1; background: %2; border: 1px solid %3; padding: 2px; }
QSplitter::handle { background: %3; }
QMenuBar { background: %2; border-bottom: 1px solid %3; }
QMenuBar::item { padding: 3px 7px; background: transparent; }
QMenuBar::item:selected { background: %4; color: %5; }
QMenu { background: %2; border: 1px solid %3; padding: 1px; }
QMenu::item { padding: 3px 20px 3px 22px; }
QMenu::item:selected { background: %4; color: %5; }
QMenu::separator { height: 1px; background: %3; margin: 2px 0; }
QToolBar { background: %2; border: none; border-bottom: 1px solid %3; spacing: 1px; padding: 1px 2px; }
QToolBar::separator { width: 1px; background: %3; margin: 3px 4px; }
QToolButton { border: 1px solid transparent; border-radius: 0; padding: 2px; background: transparent; }
QToolButton:hover { border-color: %10; background: %11; }
QToolButton:pressed, QToolButton:checked { border-color: %3; background: %12; }
QTabBar { background: %2; }
QTabBar::tab { background: %2; color: %6; border: 1px solid %3; border-bottom: none;
               padding: 3px 6px 3px 6px; margin-right: -1px; min-width: 60px; max-width: 200px; }
QTabBar::tab:selected { background: %7; color: %1; }
QTabBar::tab:hover:!selected { background: %11; }
QLineEdit, QPlainTextEdit, QTextEdit { background: %8; border: 1px solid %3; border-radius: 0; padding: 2px;
               selection-background-color: %4; selection-color: %5; }
QTreeView, QListView { background: %9; border: none; outline: 0; }
QStatusBar { background: %2; color: %6; border-top: 1px solid %3; }
QStatusBar::item { border: none; }
QStatusBar QLabel { padding: 0 4px; }
QScrollBar:vertical { background: %9; width: 11px; margin: 0; border-left: 1px solid %3; }
QScrollBar::handle:vertical { background: %13; min-height: 24px; margin: 1px; }
QScrollBar::handle:vertical:hover { background: %14; }
QScrollBar:horizontal { background: %9; height: 11px; margin: 0; border-top: 1px solid %3; }
QScrollBar::handle:horizontal { background: %13; min-width: 24px; margin: 1px; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: none; }
QAbstractScrollArea::corner { background: %9; }
QLineEdit:focus, QPlainTextEdit:focus, QTextEdit:focus { border-color: %15; }
)")
                             .arg(hex(c.text), hex(c.window), hex(c.border), hex(c.highlight), hex(c.highlightText),
                                  hex(c.textDim), hex(c.chatBg), hex(c.chatBg), hex(c.sidebar))
                             .arg(hex(mix(c.window, c.text, 0.18)), hex(mix(c.window, c.text, 0.08)), hex(mix(c.window, c.border, 0.6)),
                                  hex(mix(c.sidebar, c.text, 0.17)), hex(mix(c.sidebar, c.text, 0.265)), hex(mix(c.border, c.text, 0.41)))
                         + controlsStyleSheet());
}

} // namespace tc::theme
