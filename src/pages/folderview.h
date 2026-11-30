#pragma once

#include "disk.h"

#include <QHash>
#include <QIcon>
#include <QStringList>
#include <QWidget>

#include <functional>

class QLabel;
class QPoint;
class QProgressBar;
class QPushButton;
class QSortFilterProxyModel;
class QStandardItemModel;
class QToolButton;
class QTreeView;
class QHBoxLayout;
class QScrollArea;

class FolderView : public QWidget
{
    Q_OBJECT
public:
    FolderView(QWidget *parent, std::function<void(bool)> leave);
    ~FolderView() override;

    void start(const QString &path, bool showHidden = true, const QHash<QString, qint64> &excluded = {});
    void stop();

protected:
    bool eventFilter(QObject *watched, QEvent *event) override;

private:
    void open(const QString &path);
    void goBack();
    void buildCrumbs();
    void onEntries(const QVector<FolderEntry> &entries);
    void onDone(qint64 total);
    void updateSummary();
    void updateShares();
    QStringList selectedPaths() const;
    qint64 selectedSize() const;
    void trash();
    void confirmDelete();
    void removePaths(const QStringList &paths,
                     const std::function<QVector<DeleteFailure>(const QStringList &)> &action,
                     const QString &errorTitle);
    void showInFileManager();
    void showContextMenu(const QPoint &position);
    void activate(const QModelIndex &index);
    QIcon iconFor(const FolderEntry &entry);

    std::function<void(bool)> leave_;
    QString path_;
    FolderScanner *scanner_ = nullptr;
    qint64 total_ = 0;
    bool changed_ = false;
    bool showHidden_ = true;
    QHash<QString, qint64> excluded_;
    bool pinned_ = true;

    QToolButton *backButton_ = nullptr;
    QWidget *crumbsWidget_ = nullptr;
    QHBoxLayout *crumbsLayout_ = nullptr;
    QScrollArea *crumbsScroll_ = nullptr;
    QProgressBar *spinner_ = nullptr;
    QToolButton *refreshButton_ = nullptr;
    QTreeView *view_ = nullptr;
    QStandardItemModel *model_ = nullptr;
    QSortFilterProxyModel *proxy_ = nullptr;
    QLabel *note_ = nullptr;
    QLabel *summary_ = nullptr;
    QPushButton *showButton_ = nullptr;
    QPushButton *trashButton_ = nullptr;
    QHash<QString, QIcon> icons_;
};
