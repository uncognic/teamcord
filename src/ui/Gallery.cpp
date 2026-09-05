#include "ui/Gallery.h"

#include <QActionGroup>
#include <QCheckBox>
#include <QComboBox>
#include <QDialogButtonBox>
#include <QGridLayout>
#include <QGroupBox>
#include <QHeaderView>
#include <QLabel>
#include <QLineEdit>
#include <QMenu>
#include <QProgressBar>
#include <QPushButton>
#include <QRadioButton>
#include <QSlider>
#include <QSpinBox>
#include <QTabWidget>
#include <QTableWidget>
#include <QVBoxLayout>

namespace tc {

QWidget *makeGallery()
{
    auto *w = new QWidget;
    w->setWindowTitle(QStringLiteral("Teamcord controls"));
    w->setAutoFillBackground(true);
    auto *grid = new QGridLayout(w);
    grid->setSpacing(8);

    auto *buttons = new QGroupBox(QStringLiteral("Buttons"), w);
    auto *bl = new QVBoxLayout(buttons);
    bl->addWidget(new QPushButton(QStringLiteral("Normal"), buttons));
    auto *def = new QPushButton(QStringLiteral("Default"), buttons);
    def->setDefault(true);
    bl->addWidget(def);
    auto *dis = new QPushButton(QStringLiteral("Disabled"), buttons);
    dis->setEnabled(false);
    bl->addWidget(dis);
    auto *tog = new QPushButton(QStringLiteral("Checked"), buttons);
    tog->setCheckable(true);
    tog->setChecked(true);
    bl->addWidget(tog);
    auto *box = new QDialogButtonBox(QDialogButtonBox::Ok | QDialogButtonBox::Cancel, buttons);
    bl->addWidget(box);
    grid->addWidget(buttons, 0, 0);

    auto *inputs = new QGroupBox(QStringLiteral("Inputs"), w);
    auto *il = new QVBoxLayout(inputs);
    auto *combo = new QComboBox(inputs);
    combo->addItems({ QStringLiteral("Online"), QStringLiteral("Idle"), QStringLiteral("Do Not Disturb") });
    il->addWidget(combo);
    auto *ecombo = new QComboBox(inputs);
    ecombo->setEditable(true);
    ecombo->addItem(QStringLiteral("Editable combo"));
    il->addWidget(ecombo);
    auto *line = new QLineEdit(inputs);
    line->setPlaceholderText(QStringLiteral("Line edit"));
    il->addWidget(line);
    auto *spin = new QSpinBox(inputs);
    spin->setValue(42);
    il->addWidget(spin);
    auto *dspin = new QDoubleSpinBox(inputs);
    dspin->setValue(1.5);
    il->addWidget(dspin);
    grid->addWidget(inputs, 0, 1);

    auto *checks = new QGroupBox(QStringLiteral("Toggles"), w);
    auto *cl = new QVBoxLayout(checks);
    auto *c1 = new QCheckBox(QStringLiteral("Checked"), checks);
    c1->setChecked(true);
    cl->addWidget(c1);
    cl->addWidget(new QCheckBox(QStringLiteral("Unchecked"), checks));
    auto *c3 = new QCheckBox(QStringLiteral("Disabled"), checks);
    c3->setEnabled(false);
    cl->addWidget(c3);
    auto *r1 = new QRadioButton(QStringLiteral("Radio on"), checks);
    r1->setChecked(true);
    cl->addWidget(r1);
    cl->addWidget(new QRadioButton(QStringLiteral("Radio off"), checks));
    grid->addWidget(checks, 0, 2);

    auto *ranges = new QGroupBox(QStringLiteral("Ranges"), w);
    auto *rl = new QVBoxLayout(ranges);
    auto *slider = new QSlider(Qt::Horizontal, ranges);
    slider->setValue(60);
    rl->addWidget(slider);
    auto *progress = new QProgressBar(ranges);
    progress->setValue(35);
    rl->addWidget(progress);
    grid->addWidget(ranges, 1, 0);

    auto *tabs = new QTabWidget(w);
    auto *table = new QTableWidget(3, 3);
    table->setHorizontalHeaderLabels({ QStringLiteral("Name"), QStringLiteral("Status"), QStringLiteral("Ping") });
    table->verticalHeader()->hide();
    for (int r = 0; r < 3; ++r)
        for (int col = 0; col < 3; ++col)
            table->setItem(r, col, new QTableWidgetItem(QStringLiteral("cell %1,%2").arg(r).arg(col)));
    tabs->addTab(table, QStringLiteral("Table"));
    tabs->addTab(new QWidget, QStringLiteral("Second"));
    grid->addWidget(tabs, 1, 1);

    // a menu can't be opened during a grab, so render one into a label
    auto *menu = new QMenu(w);
    menu->addAction(QStringLiteral("Plain item"));
    QAction *on = menu->addAction(QStringLiteral("Checkable on"));
    on->setCheckable(true);
    on->setChecked(true);
    QAction *off = menu->addAction(QStringLiteral("Checkable off"));
    off->setCheckable(true);
    menu->addSeparator();
    auto *group = new QActionGroup(menu);
    for (const char *name : { "Exclusive A", "Exclusive B" }) {
        QAction *a = menu->addAction(QString::fromLatin1(name));
        a->setCheckable(true);
        group->addAction(a);
    }
    group->actions().first()->setChecked(true);
    menu->addAction(QStringLiteral("Disabled item"))->setEnabled(false);
    menu->ensurePolished();
    menu->adjustSize();
    auto *menuShot = new QLabel(w);
    menuShot->setPixmap(menu->grab());
    grid->addWidget(menuShot, 1, 2, Qt::AlignTop);

    return w;
}

} // namespace tc
