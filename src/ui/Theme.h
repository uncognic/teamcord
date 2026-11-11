#pragma once

#include <QColor>
#include <QFont>

class QApplication;

namespace tc::theme {

struct Colors {
    QColor window;      // menus, toolbars, frames
    QColor sidebar;     // channel tree, member list
    QColor chatBg;
    QColor chatHover;
    QColor headerBg;    // per-channel header strip
    QColor sectionBg;   // tree section bars
    QColor border;      // 1px lines between panes
    QColor text;
    QColor textDim;
    QColor textMuted;
    QColor textBright;
    QColor highlight;
    QColor highlightText;
    QColor link;
    QColor mentionText;
    QColor mentionBg;
    QColor mentionRowBg;
    QColor mentionBar;
    QColor embedBg;
    QColor codeBg;
    QColor badgeBg;
    QColor badgeMention;
    QColor online;
    QColor idle;
    QColor dnd;
    QColor offline;
    QColor channelText; // a channel or member name with nothing new
    QColor rowHover;    // a row under the mouse in the tree and member list
};

const Colors &colors();
// the colours as a json file to edit (theme files override what they name), and back
QByteArray toJson(const Colors &c);
// the dark or light set, by name
Colors base(const QString &name);

QFont uiFont();
QFont chatFont();
QFont monoFont();
QFont smallFont();

void apply(QApplication &app);

} // namespace tc::theme
