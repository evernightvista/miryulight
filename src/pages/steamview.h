#pragma once

#include "chunk.h"

#include <QHash>
#include <QPair>
#include <QSet>
#include <QStringList>

class Measurer;
class QItemSelectionModel;
class QLabel;
class QModelIndex;
class QProgressBar;
class QSortFilterProxyModel;
class QStandardItem;
class QStandardItemModel;
class QToolButton;
class QTreeView;

class SteamView : public ChunkView
{
    Q_OBJECT
public:
    SteamView(StoragePage *page, std::function<void()> leave);

    void load() override;
    void stop() override;

private:
    struct Game {
        QString key;
        QString name;
        QString library;
        qint64 size = 0;
        qint64 played = 0;
        bool tool = false;
        bool leftovers = false;
        QStringList extras;
    };

    void goBack();
    void onMeasured(const QString &path, qint64 size);
    void updateRow(const QString &key);
    void updateSummary();
    void rebuildModel();
    QItemSelectionModel *selectionModel() const;
    QStringList selectedKeys() const;

    std::function<void()> leave_;
    QTreeView *view_ = nullptr;
    QStandardItemModel *model_ = nullptr;
    QSortFilterProxyModel *proxy_ = nullptr;
    QLabel *summary_ = nullptr;
    QProgressBar *spinner_ = nullptr;
    Measurer *measurer_ = nullptr;

    QVector<Game> games_;
    QHash<QString, QHash<QString, qint64>> parts_;
    QHash<QString, QString> owners_;
    QSet<QString> pending_;
    QHash<QString, QPair<QStandardItem *, QStandardItem *>> rowItems_;   // name, size
    QHash<QString, Game> gameByKey_;
};
