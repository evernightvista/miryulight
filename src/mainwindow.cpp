#include "mainwindow.h"

#include "pages/appspage.h"
#include "pages/batterypage.h"
#include "pages/processespage.h"
#include "pages/resourcespage.h"
#include "pages/storagepage.h"
#include "proc.h"

#include <QCloseEvent>
#include <QFrame>
#include <QFutureWatcher>
#include <QHBoxLayout>
#include <QIcon>
#include <QListWidget>
#include <QListWidgetItem>
#include <QSignalBlocker>
#include <QStackedWidget>
#include <QStyle>
#include <QTimer>
#include <QVBoxLayout>
#include <QtConcurrent>

#include <unistd.h>

MainWindow::MainWindow(QWidget *parent)
    : QMainWindow(parent)
{
    setWindowTitle(QStringLiteral("MiryuLight"));
    setWindowIcon(sl::themedIcon(QStringLiteral("miryulight"), QStyle::SP_ComputerIcon));
    resize(900, 700);

    auto *central = new QWidget;
    auto *layout = new QHBoxLayout(central);
    layout->setContentsMargins(0, 0, 0, 0);
    layout->setSpacing(0);

    sidebar_ = new QListWidget;
    sidebar_->setIconSize(QSize(20, 20));
    sidebar_->setSpacing(2);
    sidebar_->setFixedWidth(190);
    sidebar_->setFrameShape(QFrame::NoFrame);
    updateSidebarStyle();
    layout->addWidget(sidebar_, 0);

    stack_ = new QStackedWidget;
    layout->addWidget(stack_, 1);
    setCentralWidget(central);

    scanner_ = new ProcessScanner(this);

    resources_ = new ResourcesPage(&settings_);
    addPage(QStringLiteral("resources"), sl::translate("Resources"), QStringLiteral("utilities-system-monitor"),
            resources_);

    processes_ = new ProcessesPage(&settings_, scanner_);
    addPage(QStringLiteral("processes"), sl::translate("Processes"), QStringLiteral("view-list-details"),
            processes_);

    // The battery page queries UPower over D-Bus, which blocks for a while when
    // upowerd is cold; it is created once the window is on screen (startupTasks).
    battery_ = nullptr;

    storage_ = new StoragePage(&settings_);
    addPage(QStringLiteral("storage"), sl::translate("Storage"), QStringLiteral("drive-harddisk"), storage_);

    connect(sidebar_, &QListWidget::currentRowChanged, this, &MainWindow::onPageChanged);

    const QString saved = settings_.string(QStringLiteral("General"), QStringLiteral("page"),
                                           QStringLiteral("resources"));
    // The apps and battery pages are created once their background probes finish,
    // so they are not selectable yet; remember the choice and switch when ready.
    // Selecting the row here must not run the page's first refresh: scanning
    // processes or mounts belongs after the first frame (see startupTasks()).
    if (rowOf(saved) < 0) {
        pendingPage_ = saved;
        sidebar_->setCurrentRow(0);
    } else {
        showPage(saved);
    }

    timer_ = new QTimer(this);
    connect(timer_, &QTimer::timeout, this, &MainWindow::onTick);
    timer_->start(1000);

    const QByteArray geometry = settings_.string(QStringLiteral("Window"), QStringLiteral("geometry")).toLatin1();
    if (!geometry.isEmpty()) {
        restoreGeometry(QByteArray::fromBase64(geometry));
    }

    resources_->setActive(currentPageName() == QStringLiteral("resources"));
    // Everything below touches /proc, UPower, sensors or the desktop catalog.
    // Run it once the window is actually on screen: a zero timer can still fire
    // before the first paint, and a cold UPower service takes seconds to answer.
    QTimer::singleShot(1500, this, [this] {
        if (!started_) {
            started_ = true;
            startupTasks();
        }
    });
}

void MainWindow::startupTasks()
{
    resources_->initializeSensors();
    onTick();

    battery_ = new BatteryPage(&settings_, this);
    connect(battery_, &BatteryPage::devicesChanged, this, &MainWindow::updateBatteryPage);
    updateBatteryPage();

    detectApps();
}

void MainWindow::detectApps()
{
    if (apps_ != nullptr) {
        return;
    }
    auto *watcher = new QFutureWatcher<AppDetectionResult>(this);
    connect(watcher, &QFutureWatcher<AppDetectionResult>::finished, this, [this, watcher] {
        const AppDetectionResult result = watcher->result();
        watcher->deleteLater();
        if (!result.hasApps) {
            return;
        }
        catalog_ = result.catalog;
        apps_ = new AppsPage(&settings_, scanner_, catalog_.get());

        const QString current = currentPageName();
        const QSignalBlocker blocker(sidebar_);
        int index = rowOf(QStringLiteral("processes"));
        if (index < 0) {
            index = stack_->count();
        }
        stack_->insertWidget(index, apps_);
        sidebar_->insertItem(index, makeItem(QStringLiteral("apps"), sl::translate("Apps"),
                                             QStringLiteral("applications-system")));

        const QString target = pendingPage_ == QLatin1String("apps") ? pendingPage_ : current;
        const int row = rowOf(target);
        if (row >= 0) {
            sidebar_->setCurrentRow(row);
            stack_->setCurrentIndex(row);
            if (target != current) {
                onPageChanged(row);
            }
            if (target == pendingPage_) {
                pendingPage_.clear();
            }
        }
    });
    watcher->setFuture(QtConcurrent::run([] {
        AppDetectionResult result;
        result.catalog = std::make_shared<Catalog>();
        ProcessScanner scanner;
        ScanFeatures features;
        features.unit = true;
        features.command = true;
        const auto processes = scanner.scanNow(features);
        result.hasApps = !groupApps(processes, username(getuid()), *result.catalog).isEmpty();
        return result;
    }));
}

MainWindow::~MainWindow()
{
}

QListWidgetItem *MainWindow::makeItem(const QString &name, const QString &title, const QString &icon) const
{
    auto *item = new QListWidgetItem(sl::themedIcon(icon, QStyle::SP_FileIcon), title);
    item->setData(Qt::UserRole, name);
    return item;
}

void MainWindow::addPage(const QString &name, const QString &title, const QString &icon, QWidget *page)
{
    stack_->addWidget(page);
    sidebar_->addItem(makeItem(name, title, icon));
}

int MainWindow::rowOf(const QString &name) const
{
    for (int row = 0; row < sidebar_->count(); ++row) {
        if (sidebar_->item(row)->data(Qt::UserRole).toString() == name) {
            return row;
        }
    }
    return -1;
}

QString MainWindow::currentPageName() const
{
    const int row = sidebar_->currentRow();
    if (row < 0) {
        return QString();
    }
    return sidebar_->item(row)->data(Qt::UserRole).toString();
}

void MainWindow::showPage(const QString &name)
{
    const int row = rowOf(name);
    if (row >= 0) {
        sidebar_->setCurrentRow(row);
    }
}

void MainWindow::activateFromLauncher(const QString &page, const QString &activationToken)
{
    if (!page.isEmpty()) {
        showPage(page);
    }
    // Plasma hands the launch token to the second process. Forward it so KWin
    // can associate this activation with the menu action, including on Wayland.
    if (!activationToken.isEmpty()) {
        const QByteArray token = activationToken.toUtf8();
        qputenv("XDG_ACTIVATION_TOKEN", token);
        qputenv("DESKTOP_STARTUP_ID", token);
    }
    if (isMinimized()) {
        setWindowState(windowState() & ~Qt::WindowMinimized);
    }
    show();
    raise();
    activateWindow();
}

void MainWindow::onPageChanged(int row)
{
    if (row < 0) {
        return;
    }
    stack_->setCurrentIndex(row);
    const QString name = currentPageName();
    settings_.setString(QStringLiteral("General"), QStringLiteral("page"), name);
    resources_->setActive(name == QStringLiteral("resources"));
    // Before the first frame only remember the page; startupTasks() refreshes it.
    if (started_) {
        onTick();
    }
}

void MainWindow::onTick()
{
    const QColor accent = sl::accentColor();
    if (accent != lastAccent_) {
        lastAccent_ = accent;
        updateSidebarStyle();
    }
    resources_->refresh();
    const QString name = currentPageName();
    if (name == QStringLiteral("processes")) {
        processes_->refresh();
    } else if (name == QStringLiteral("apps") && apps_ != nullptr) {
        apps_->refresh();
    } else if (name == QStringLiteral("battery") && battery_ != nullptr) {
        battery_->refresh();
    } else if (name == QStringLiteral("storage")) {
        storage_->refresh();
    }
}

void MainWindow::updateSidebarStyle()
{
    const QColor accent = sl::accentColor();
    lastAccent_ = accent;
    sidebar_->setStyleSheet(QString(
        "QListWidget { border-right: 1px solid palette(mid); padding: 6px; }"
        "QListWidget::item { padding: 8px; border-radius: 6px; }"
        "QListWidget::item:hover { background: rgba(%1, %2, %3, 0.10); }"
        "QListWidget::item:selected { background: rgba(%1, %2, %3, 0.22);"
        " color: palette(text); }")
        .arg(accent.red())
        .arg(accent.green())
        .arg(accent.blue()));
    sidebar_->style()->unpolish(sidebar_);
    sidebar_->style()->polish(sidebar_);
    sidebar_->update();
}

void MainWindow::updateThemeStyles()
{
    updateSidebarStyle();
    // Palette roles used by style sheets are cached by QStyleSheetStyle.
    // Re-polish styled widgets so light/dark changes do not leave the sidebar,
    // section headings and secondary labels in the previous color scheme.
    for (QWidget *widget : findChildren<QWidget *>()) {
        if (widget == sidebar_ || widget->styleSheet().isEmpty()) {
            continue;
        }
        widget->style()->unpolish(widget);
        widget->style()->polish(widget);
        widget->update();
    }
}

bool MainWindow::event(QEvent *event)
{
    if (event->type() == QEvent::ApplicationPaletteChange) {
        updateThemeStyles();
    } else if (event->type() == QEvent::Paint && !started_) {
        // The window has been painted, so start-up work can no longer make the
        // application look like it failed to launch.
        started_ = true;
        QTimer::singleShot(0, this, &MainWindow::startupTasks);
    }
    return QMainWindow::event(event);
}

void MainWindow::updateBatteryPage()
{
    const bool hasDevices = battery_->hasDevices();
    const bool present = rowOf(QStringLiteral("battery")) >= 0;
    if (hasDevices == present) {
        return;
    }

    const QString current = currentPageName();
    const QSignalBlocker blocker(sidebar_);
    if (hasDevices) {
        int index = rowOf(QStringLiteral("storage"));
        if (index < 0) {
            index = sidebar_->count();
        }
        stack_->insertWidget(index, battery_);
        sidebar_->insertItem(index, makeItem(QStringLiteral("battery"), sl::translate("Battery"),
                                             QStringLiteral("battery")));
    } else {
        const int index = rowOf(QStringLiteral("battery"));
        stack_->removeWidget(battery_);
        delete sidebar_->takeItem(index);
        battery_->setParent(this);
    }

    QString target = !hasDevices && current == QStringLiteral("battery")
        ? QStringLiteral("resources")
        : current;
    if (!pendingPage_.isEmpty() && rowOf(pendingPage_) >= 0) {
        target = pendingPage_;
    }
    const int row = rowOf(target);
    if (row >= 0) {
        sidebar_->setCurrentRow(row);
        stack_->setCurrentIndex(row);
        if (target != current) {
            onPageChanged(row);
        }
        if (target == pendingPage_) {
            pendingPage_.clear();
        }
    }
}

void MainWindow::closeEvent(QCloseEvent *event)
{
    settings_.setString(QStringLiteral("Window"), QStringLiteral("geometry"),
                        QString::fromLatin1(saveGeometry().toBase64()));
    settings_.sync();
    if (resources_ != nullptr) {
        resources_->stop();
    }
    if (storage_ != nullptr) {
        storage_->stop();
    }
    QMainWindow::closeEvent(event);
}
