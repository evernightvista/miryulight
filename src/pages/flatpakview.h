#pragma once

#include "chunk.h"

#include <QHash>
#include <QPair>
#include <QSet>
#include <QStringList>

class Measurer;
class QItemSelectionModel;
class QLabel;
class QProgressBar;
class QSortFilterProxyModel;
class QStandardItem;
class QStandardItemModel;
class QToolButton;
class QTreeView;

class FlatpakView : public ChunkView
{
    Q_OBJECT
public:
    FlatpakView(StoragePage *page, std::function<void()> leave);

    void load() override;
    void stop() override;

private:
    struct Ref {
        QString key;
        QString name;
        QString id;
        QString branch;
        QString installation;
        bool app = false;
        bool user = false;
        qint64 size = 0;
    };

    void goBack();
    void onMeasured(const QString &path, qint64 size);
    void updateRow(const QString &key);
    void updateSummary();
    QStringList selectedKeys() const;

    std::function<void()> leave_;
    QTreeView *view_ = nullptr;
    QStandardItemModel *model_ = nullptr;
    QSortFilterProxyModel *proxy_ = nullptr;
    QLabel *summary_ = nullptr;
    QProgressBar *spinner_ = nullptr;
    Measurer *measurer_ = nullptr;

    QHash<QString, qint64> data_;
    QHash<QString, qint64> sizes_;
    QHash<QString, QString> owners_;
    QSet<QString> pending_;
    QHash<QString, QPair<QStandardItem *, QStandardItem *>> rowItems_;
    QVector<Ref> refs_;
};
