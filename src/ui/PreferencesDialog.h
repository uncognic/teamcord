#pragma once

#include "model/Prefs.h"

#include <QDialog>

#include <functional>
#include <list>

class QGroupBox;
class QListWidget;
class QStackedWidget;
class QVBoxLayout;

namespace tc {

// a page list on the left, grouped options on the right. nothing changes until OK or Apply
class PreferencesDialog : public QDialog
{
    Q_OBJECT
public:
    explicit PreferencesDialog(QWidget *parent = nullptr);

private:
    struct Page {
        QWidget *widget = nullptr;
        QVBoxLayout *columns[2] = {};
        QList<Prefs::Key> keys;
    };
    Page &addPage(const QString &title, const QString &icon);
    QGroupBox *addGroup(Page &page, int column, const QString &title);

    // one option each, bound to its preference
    void check(Page &page, QGroupBox *group, Prefs::Key key, const QString &label, const QString &tip = {});
    void spin(Page &page, QGroupBox *group, Prefs::Key key, const QString &label, int min, int max,
              const QString &suffix = {}, const QString &tip = {});
    void combo(Page &page, QGroupBox *group, Prefs::Key key, const QString &label,
               const QList<std::pair<QString, QVariant>> &options, const QString &tip = {});
    void line(Page &page, QGroupBox *group, Prefs::Key key, const QString &label, const QString &placeholder = {},
              const QString &tip = {});
    void fontFamily(Page &page, QGroupBox *group, Prefs::Key key, const QString &label);
    // a key combination, as a QKeySequence's portable text
    void hotkey(Page &page, QGroupBox *group, Prefs::Key key, const QString &label, const QString &tip = {});
    // a note under a group, for things that take effect later
    void note(QGroupBox *group, const QString &text);

    void buildPages();
    void apply();
    void restoreDefaults();

    QListWidget *pageList;
    QStackedWidget *stack;
    std::list<Page> pages; // a list, so the Page& handed out while building stay valid
    // what each control holds now, and how to put a value back in it
    QHash<int, std::function<QVariant()>> read;
    QHash<int, std::function<void(const QVariant &)>> write;
};

} // namespace tc
