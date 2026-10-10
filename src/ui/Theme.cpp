#include "ui/Theme.h"

#include "model/Prefs.h"

#include <QApplication>
#include <QPalette>
#include <QStyleFactory>

namespace tc::theme {

const Colors &colors()
{
    // flat neutral grays, no tints
    static const Colors c {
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
    };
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
    const QString button = QStringLiteral("#424242");
    const QString buttonHover = QStringLiteral("#4b4b4b");
    const QString edge = QStringLiteral("#555555");

    return QStringLiteral(R"(
QPushButton { background: %1; color: %4; border: 1px solid %3; padding: 3px 12px; min-width: 56px; }
QPushButton:hover { background: %2; border-color: %7; }
QPushButton:pressed, QPushButton:checked { background: %5; }
QPushButton:default { border-color: #7a7a7a; }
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
QCheckBox::indicator:hover { border-color: #808080; }
QCheckBox::indicator:checked, QMenu::indicator:non-exclusive:checked { image: url(:/ui/check.svg); }
QCheckBox::indicator:disabled { border-color: %3; }
QRadioButton::indicator, QMenu::indicator:exclusive { width: 11px; height: 11px; border: 1px solid %7; border-radius: 6px; background: %5; }
QRadioButton::indicator:hover { border-color: #808080; }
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
QSlider::sub-page:horizontal { background: #6f8fae; border: 1px solid %3; }
QSlider::handle:horizontal { width: 8px; margin: -6px 0; background: #9a9a9a; border: 1px solid %3; }
QSlider::handle:horizontal:hover { background: #b4b4b4; }
QSlider::groove:vertical { width: 4px; background: %5; border: 1px solid %3; }
QSlider::handle:vertical { height: 8px; margin: 0 -6px; background: #9a9a9a; border: 1px solid %3; }

QProgressBar { background: %5; border: 1px solid %3; text-align: center; color: %4; max-height: 14px; }
QProgressBar::chunk { background: #5f8a5f; }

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
        .arg(c.highlightText.name());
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
QToolButton:hover { border-color: #555; background: #444; }
QToolButton:pressed, QToolButton:checked { border-color: %3; background: #2a2a2a; }
QTabBar { background: %2; }
QTabBar::tab { background: %2; color: %6; border: 1px solid %3; border-bottom: none;
               padding: 3px 6px 3px 6px; margin-right: -1px; min-width: 60px; max-width: 200px; }
QTabBar::tab:selected { background: %7; color: %1; }
QTabBar::tab:hover:!selected { background: #444; }
QLineEdit, QPlainTextEdit, QTextEdit { background: %8; border: 1px solid %3; border-radius: 0; padding: 2px;
               selection-background-color: %4; selection-color: %5; }
QTreeView, QListView { background: %9; border: none; outline: 0; }
QStatusBar { background: %2; color: %6; border-top: 1px solid %3; }
QStatusBar::item { border: none; }
QStatusBar QLabel { padding: 0 4px; }
QScrollBar:vertical { background: %9; width: 11px; margin: 0; border-left: 1px solid %3; }
QScrollBar::handle:vertical { background: #4c4c4c; min-height: 24px; margin: 1px; }
QScrollBar::handle:vertical:hover { background: #5c5c5c; }
QScrollBar:horizontal { background: %9; height: 11px; margin: 0; border-top: 1px solid %3; }
QScrollBar::handle:horizontal { background: #4c4c4c; min-width: 24px; margin: 1px; }
QScrollBar::add-line, QScrollBar::sub-line { width: 0; height: 0; }
QScrollBar::add-page, QScrollBar::sub-page { background: none; }
QAbstractScrollArea::corner { background: %9; }
QLineEdit:focus, QPlainTextEdit:focus, QTextEdit:focus { border-color: #6a6a6a; }
)")
                             .arg(hex(c.text), hex(c.window), hex(c.border), hex(c.highlight), hex(c.highlightText),
                                  hex(c.textDim), hex(c.chatBg), hex(c.chatBg), hex(c.sidebar))
                         + controlsStyleSheet());
}

} // namespace tc::theme
