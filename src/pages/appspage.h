#pragma once

#include "platform.h"
#include "processscanner.h"

#include <QHash>
#include <QIcon>
#include <QSet>
#include <QVector>
#include <QWidget>

#include <optional>

class QAction;
class QCheckBox;
class QComboBox;
class QLineEdit;
class QModelIndex;
class QPoint;
class QPushButton;
class QSortFilterProxyModel;
class QStandardItemModel;
class QToolButton;
class QTreeView;

struct AppInfo {
    QString id;
    QString name;
    QString icon;
};

class Catalog
{
public:
    Catalog();
    std::optional<AppInfo> fromUnit(const QString &unit) const;
    std::optional<AppInfo> fromProcess(const Process &process) const;

private:
    QHash<QString, AppInfo> byId_;
    QHash<QString, AppInfo> byProgram_;
    mutable QHash<QString, std::optional<AppInfo>> units_;
};

QHash<QString, QPair<AppInfo, QVector<Process>>> groupApps(const QVector<Process> &processes,
                                                           const QString &user, const Catalog &catalog);

class AppsPage : public QWidget
{
    Q_OBJECT
public:
    AppsPage(sl::Settings *settings, ProcessScanner *scanner, Catalog *catalog, QWidget *parent = nullptr);

    void refresh();

    struct AppRow {
        QString id;
        QString name;
        QString icon;
        int processes = 0;
        double cpu = 0;
        double cpuTime = 0;
        qint64 memory = 0;
        qint64 swap = 0;
        double diskRead = -1;
        double diskWrite = -1;
        qint64 diskReadTotal = -1;
        qint64 diskWriteTotal = -1;
        double gpu = -1;
        qint64 videoMemory = -1;
        double videoEncoder = -1;
        double videoDecoder = -1;
        qint64 started = 0;
        int stopped = 0;
    };

private:
    void rebuild(const QVector<AppRow> &rows);
    void buildColumnMenu(const QPoint &position);
    void restoreColumns();
    void saveColumns();
    void useDefaultColumns();
    void applySortFromSettings();
    void updateActions();
    void signalSelected(const QString &action);
    void sendSignal(const QString &action, const QVector<QPair<int, qint64>> &members, const QString &key);
    ScanFeatures features() const;
    QModelIndex findRow(const QString &id) const;

    sl::Settings *settings_;
    ProcessScanner *scanner_;
    Catalog *catalog_;
    QTreeView *view_ = nullptr;
    QStandardItemModel *model_ = nullptr;
    QSortFilterProxyModel *proxy_ = nullptr;
    QVector<AppRow> lastRows_;

    QLineEdit *search_ = nullptr;
    QPushButton *endButton_ = nullptr;
    QToolButton *moreButton_ = nullptr;
    QHash<QString, QAction *> moreActions_;

    QString user_;
    QString searchText_;
    QHash<QString, QVector<QPair<int, qint64>>> members_;
    QSet<QString> signaled_;
    QHash<QString, QIcon> icons_;
    QIcon genericIcon_;
    bool restoring_ = false;
};
