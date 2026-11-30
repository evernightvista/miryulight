#pragma once

#include <QHash>
#include <QObject>
#include <QQueue>
#include <QSet>
#include <QString>
#include <QStringList>
#include <QVector>

#include <functional>
#include <optional>

struct Mount {
    QString path;
    QString device;
    QString filesystem;
};

struct Drive {
    QString mount;
    QString name;
    QString device;
    qint64 total = 0;
    qint64 used = 0;
    qint64 free = 0;
};

QString decodeMountPath(const QString &path);
QVector<Mount> readMounts();
QVector<Drive> listDrives();
const Mount *mountOf(const QString &path, const QVector<Mount> &mounts);
QStringList existing(const QStringList &paths);

// Measures how much space folders take by running du, up to three at a time.
class Measurer : public QObject
{
    Q_OBJECT
public:
    explicit Measurer(QObject *parent = nullptr);
    void measure(const QStringList &paths);
    void stop();

signals:
    void measured(const QString &path, qint64 size);   // size is -1 when the folder could not be measured

private:
    void startNext();
    void finishProcess(class QProcess *process);

    QQueue<QString> queue_;
    QHash<class QProcess *, QString> running_;
    bool stopped_ = false;
};

struct FolderEntry {
    QString path;
    QString name;
    bool isFolder = false;
    qint64 size = 0;
    qint64 modified = 0;
    bool readable = true;
};

// Lists what is directly inside a folder, with the size of each item, by running du.
class FolderScanner : public QObject
{
    Q_OBJECT
public:
    explicit FolderScanner(const QString &path, QObject *parent = nullptr);
    ~FolderScanner() override;

    void start();
    void stop();

signals:
    void entriesReady(const QVector<FolderEntry> &entries);
    void done(qint64 total);   // -1 when the total could not be measured

private:
    void readOutput();
    void finished();
    std::optional<FolderEntry> parse(const QByteArray &record);

    QString path_;
    class QProcess *process_ = nullptr;
    QByteArray pending_;
    qint64 duTotal_ = -1;
    bool stopped_ = false;
    bool reportedDone_ = false;
};

struct DeleteFailure {
    QString path;
    QString message;
};

int emptyDirectory(const QString &path);
QVector<DeleteFailure> deletePaths(const QStringList &paths);
QVector<DeleteFailure> moveToTrash(const QStringList &paths);
