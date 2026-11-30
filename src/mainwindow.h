#pragma once

#include "platform.h"

#include <QMainWindow>

#include <memory>

class AppsPage;
class BatteryPage;
class Catalog;
class ProcessScanner;
class ProcessesPage;
class QCloseEvent;
class QListWidget;
class QListWidgetItem;
class QStackedWidget;
class QTimer;
class ResourcesPage;
class StoragePage;

// Result of the deferred "are there apps to show?" scan. Building the desktop
// catalog and scanning every process costs hundreds of milliseconds on a busy
// system, so it runs in a worker thread after the first frame is on screen.
struct AppDetectionResult
{
    std::shared_ptr<Catalog> catalog;
    bool hasApps = false;
};

class MainWindow : public QMainWindow
{
    Q_OBJECT
public:
    explicit MainWindow(QWidget *parent = nullptr);
    ~MainWindow() override;

    void showPage(const QString &name);
    void activateFromLauncher(const QString &page, const QString &activationToken);

protected:
    bool event(QEvent *event) override;
    void closeEvent(QCloseEvent *event) override;

private:
    void addPage(const QString &name, const QString &title, const QString &icon, QWidget *page);
    QListWidgetItem *makeItem(const QString &name, const QString &title, const QString &icon) const;
    int rowOf(const QString &name) const;
    QString currentPageName() const;
    void onTick();
    void onPageChanged(int row);
    void updateBatteryPage();
    void updateSidebarStyle();
    void updateThemeStyles();
    void startupTasks();
    void detectApps();

    sl::Settings settings_;
    QListWidget *sidebar_ = nullptr;
    QColor lastAccent_;
    QStackedWidget *stack_ = nullptr;
    QTimer *timer_ = nullptr;
    ProcessScanner *scanner_ = nullptr;
    std::shared_ptr<Catalog> catalog_;
    QString pendingPage_;
    bool started_ = false;
    ResourcesPage *resources_ = nullptr;
    AppsPage *apps_ = nullptr;
    ProcessesPage *processes_ = nullptr;
    BatteryPage *battery_ = nullptr;
    StoragePage *storage_ = nullptr;
};
