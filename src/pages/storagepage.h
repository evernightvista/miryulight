#pragma once

#include "chunk.h"
#include "disk.h"
#include "platform.h"

#include <QHash>
#include <QPair>
#include <QSet>
#include <QVector>
#include <QWidget>

#include <optional>

class FolderView;
class QComboBox;
class QHBoxLayout;
class QLabel;
class QProgressBar;
class QPushButton;
class QStackedWidget;
class QToolButton;
class QVBoxLayout;
class ShareBar;

class StoragePage : public QWidget
{
    Q_OBJECT
public:
    explicit StoragePage(sl::Settings *settings, QWidget *parent = nullptr);
    ~StoragePage() override;

    void refresh();
    void stop();

    void browse(Chunk *chunk, bool showHidden = true, const QStringList &excludePaths = QStringList());
    void showView(Chunk *chunk);
    void openFolder(const QString &path, bool showHidden = true, const QHash<QString, qint64> &excluded = {});

private:
    struct RootScan {
        QVector<FolderEntry> entries;
        bool done = false;
        FolderScanner *scanner = nullptr;
    };

    void measure(bool force = false);
    void showDrive();
    QPair<QHash<QString, qint64>, std::optional<qint64>> attributed() const;
    std::optional<Drive> driveForPath(const QString &path, const QVector<Mount> &mounts) const;
    QVector<QPair<Chunk *, qint64>> driveFolders(const Drive &drive, const QStringList &taken, bool *scanning);
    void showList(const QVector<QPair<Chunk *, qint64>> &entries, const Drive &drive);
    void showCleanup();
    void showExploreButtons(const Drive &drive, const QVector<Mount> &mounts);
    QStringList pathsHere(Chunk *chunk) const;
    void clean(Chunk *chunk, const CleanupAction &action);
    void onDriveChanged(int index);
    void onMeasured(const QString &path, qint64 size);
    void onRootEntries(RootScan *scan, const QVector<FolderEntry> &entries);
    void onRootDone(RootScan *scan, qint64 total);
    void leaveExplorer(bool changed);
    void leaveView();

    sl::Settings *settings_;
    QStackedWidget *stack_ = nullptr;
    QWidget *overview_ = nullptr;
    FolderView *explorer_ = nullptr;
    QHash<QString, ChunkView *> views_;

    QComboBox *driveCombo_ = nullptr;
    QProgressBar *spinner_ = nullptr;
    QLabel *status_ = nullptr;
    QToolButton *refreshButton_ = nullptr;
    QLabel *usedLabel_ = nullptr;
    QLabel *freeLabel_ = nullptr;
    ShareBar *bar_ = nullptr;
    QVBoxLayout *listLayout_ = nullptr;
    QHBoxLayout *cleanupLayout_ = nullptr;
    QHBoxLayout *exploreLayout_ = nullptr;
    QLabel *note_ = nullptr;

    QVector<Drive> drives_;
    std::optional<Drive> drive_;
    QVector<Chunk *> chunks_;
    QHash<QString, qint64> sizes_;
    QSet<QString> measuring_;
    Measurer *measurer_ = nullptr;
    bool measuredOnce_ = false;
    QHash<QString, RootScan *> rootScans_;
    QVector<Chunk *> rootChunks_;
    QVector<Chunk *> retired_;
    Other otherChunk_;
    QString home_;
};
