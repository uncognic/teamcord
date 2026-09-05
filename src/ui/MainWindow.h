#pragma once

#include "model/Store.h"

#include <QMainWindow>

class QAction;
class QLabel;
class QSplitter;
class QTabBar;

namespace tc {

class ChannelPane;
class NavTree;

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWindow(Store *store, QWidget *parent = nullptr);

    void openChannel(Snowflake channelId, bool newTab);
    ChannelPane *channelPane() const { return pane; }

private:
    void setupMenus();
    void setupToolBar();
    void setupStatusBar();
    int tabFor(Snowflake channelId) const;
    void setTab(int index, Snowflake channelId);
    void closeTab(int index);

    Store *store;
    NavTree *nav;
    QTabBar *tabs;
    ChannelPane *pane;
    QSplitter *split;
    QAction *channelListAct = nullptr;
    QAction *memberListAct = nullptr;
    QLabel *statusLeft = nullptr;
    QLabel *statusRight = nullptr;
};

} // namespace tc
