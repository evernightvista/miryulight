#pragma once

#include "platform.h"
#include "processscanner.h"

#include <QHash>
#include <QIcon>
#include <QSet>
#include <QVector>
#include <QWidget>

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

class ProcessesPage : public QWidget
{
    Q_OBJECT
public:
    ProcessesPage(sl::Settings *settings, ProcessScanner *scanner, QWidget *parent = nullptr);

    void refresh();

private:
    void rebuild(const QVector<Process> &processes);
    void buildColumnMenu(const QPoint &position);
    void restoreColumns();
    void saveColumns();
    void useDefaultColumns();
    void applySortFromSettings();
    void updateActions();
    void updateMoreMenu();
    void signalSelected(const QString &action);
    void sendSignal(const QString &action, int pid, qint64 start);
    void sendPrivilegedSignal(const QString &action, int pid, qint64 start);
    ScanFeatures features() const;
    QIcon iconFor(const Process &process);
    QModelIndex findRow(int pid, qint64 start) const;

    sl::Settings *settings_;
    ProcessScanner *scanner_;
    QTreeView *view_ = nullptr;
    QStandardItemModel *model_ = nullptr;
    QSortFilterProxyModel *proxy_ = nullptr;
    QVector<Process> lastProcesses_;

    QLineEdit *search_ = nullptr;
    QComboBox *viewMode_ = nullptr;
    QCheckBox *treeCheck_ = nullptr;
    QPushButton *endButton_ = nullptr;
    QToolButton *moreButton_ = nullptr;
    QHash<QString, QAction *> moreActions_;

    QString user_;
    bool showTree_ = false;
    QString viewFilter_ = QStringLiteral("all");
    QString searchText_;
    bool expandWhenFilled_ = true;
    // Rows the user has expanded, keyed by (pid, start time). The whole model
    // is rebuilt on every refresh, so this state has to be restored afterwards
    // or the process tree collapses once per second.
    QSet<QPair<int, qint64>> expandedRows_;
    QHash<QPair<int, qint64>, QString> signaled_;
    QHash<QString, QIcon> icons_;
    QIcon genericIcon_;
    bool restoring_ = false;
    // Set while rebuild() re-expands saved rows, so those programmatic
    // expansions do not feed back into expandedRows_.
    bool restoringTree_ = false;
};
