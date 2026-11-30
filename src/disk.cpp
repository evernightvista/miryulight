#include "disk.h"

#include "platform.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QStorageInfo>

#include <sys/stat.h>
#include <sys/statvfs.h>
#include <unistd.h>

#include <algorithm>

namespace {

QSet<QString> storageFilesystems()
{
    static const QSet<QString> filesystems = {
        QStringLiteral("ext2"),  QStringLiteral("ext3"),   QStringLiteral("ext4"),   QStringLiteral("btrfs"),
        QStringLiteral("xfs"),   QStringLiteral("f2fs"),   QStringLiteral("jfs"),    QStringLiteral("reiserfs"),
        QStringLiteral("vfat"),  QStringLiteral("exfat"),  QStringLiteral("ntfs"),   QStringLiteral("ntfs3"),
        QStringLiteral("fuseblk"), QStringLiteral("zfs"),  QStringLiteral("udf"),    QStringLiteral("hfsplus"),
        QStringLiteral("bcachefs")};
    return filesystems;
}

} // namespace

QString decodeMountPath(const QString &path)
{
    QString result;
    result.reserve(path.size());
    for (int i = 0; i < path.size(); ++i) {
        const QChar ch = path.at(i);
        if (ch == QLatin1Char('\\') && i + 3 < path.size()) {
            bool ok = false;
            const uint code = path.mid(i + 1, 3).toUInt(&ok, 8);
            if (ok) {
                result.append(QChar(code));
                i += 3;
                continue;
            }
        }
        result.append(ch);
    }
    return result;
}

QVector<Mount> readMounts()
{
    QVector<Mount> mounts;
    QFile file(QStringLiteral("/proc/self/mountinfo"));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return mounts;
    }
    const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const int separator = line.indexOf(QLatin1String(" - "));
        if (separator < 0) {
            continue;
        }
        const QStringList before = line.left(separator).split(QLatin1Char(' '), Qt::SkipEmptyParts);
        const QStringList after = line.mid(separator + 3).split(QLatin1Char(' '), Qt::SkipEmptyParts);
        if (before.size() < 5 || after.size() < 2) {
            continue;
        }
        const QString filesystem = after.at(0);
        const QString device = after.at(1);
        const QString path = decodeMountPath(before.at(4));
        if (storageFilesystems().contains(filesystem) && device.startsWith(QLatin1String("/dev/"))
            && !device.startsWith(QLatin1String("/dev/loop"))) {
            mounts.append({path, device, filesystem});
        }
    }
    return mounts;
}

QVector<Drive> listDrives()
{
    QHash<QString, QString> names;
    for (const QStorageInfo &volume : QStorageInfo::mountedVolumes()) {
        const QString root = volume.rootPath();
        if (!root.isEmpty()) {
            names.insert(root, volume.displayName().isEmpty() ? QFileInfo(root).fileName() : volume.displayName());
        }
    }

    QHash<QString, Mount> byDevice;
    for (const Mount &mount : readMounts()) {
        if (mount.path == QLatin1String("/boot") || mount.path.startsWith(QLatin1String("/boot/"))) {
            continue;
        }
        if (!QFileInfo(mount.path).isDir()) {
            continue;
        }
        const auto known = byDevice.constFind(mount.device);
        if (known == byDevice.constEnd() || mount.path.size() < known->path.size()) {
            byDevice.insert(mount.device, mount);
        }
    }

    QVector<Drive> drives;
    for (const Mount &mount : byDevice) {
        struct statvfs stats;
        if (statvfs(QFile::encodeName(mount.path).constData(), &stats) != 0) {
            continue;
        }
        const qint64 total = static_cast<qint64>(stats.f_blocks) * stats.f_frsize;
        if (total <= 0) {
            continue;
        }
        QString name;
        if (mount.path == QLatin1String("/")) {
            name = sl::translate("System drive");
        } else {
            name = names.value(mount.path);
            if (name.isEmpty()) {
                name = QFileInfo(mount.path).fileName();
            }
        }
        drives.append({mount.path, name, mount.device, total,
                       static_cast<qint64>(stats.f_blocks - stats.f_bfree) * stats.f_frsize,
                       static_cast<qint64>(stats.f_bavail) * stats.f_frsize});
    }

    // Containers and some live systems keep / on an overlay. /proc/self/mountinfo
    // then lists no block device for it, so fall back to QStorageInfo for the root
    // volume and keep the original "System drive" entry.
    const bool haveRoot = std::any_of(drives.begin(), drives.end(), [](const Drive &drive) {
        return drive.mount == QLatin1String("/");
    });
    if (!haveRoot) {
        for (const QStorageInfo &volume : QStorageInfo::mountedVolumes()) {
            if (volume.rootPath() != QLatin1String("/") || !volume.isValid() || !volume.isReady()
                || volume.bytesTotal() <= 0) {
                continue;
            }
            drives.prepend({QStringLiteral("/"), sl::translate("System drive"), volume.device(),
                            volume.bytesTotal(), volume.bytesTotal() - volume.bytesFree(),
                            volume.bytesAvailable()});
            break;
        }
    }

    std::sort(drives.begin(), drives.end(), [](const Drive &a, const Drive &b) {
        return std::make_tuple(a.mount != QLatin1String("/"), a.mount)
            < std::make_tuple(b.mount != QLatin1String("/"), b.mount);
    });
    return drives;
}

const Mount *mountOf(const QString &path, const QVector<Mount> &mounts)
{
    const QString real = QFileInfo(path).canonicalFilePath().isEmpty() ? path : QFileInfo(path).canonicalFilePath();
    const Mount *best = nullptr;
    for (const Mount &mount : mounts) {
        const QString prefix = mount.path.endsWith(QLatin1Char('/')) ? mount.path : mount.path + QLatin1Char('/');
        if (real == mount.path || real.startsWith(prefix)) {
            if (best == nullptr || mount.path.size() > best->path.size()) {
                best = &mount;
            }
        }
    }
    return best;
}

QStringList existing(const QStringList &paths)
{
    QStringList found;
    for (const QString &path : paths) {
        const QString real = QFileInfo(path).canonicalFilePath();
        const QString target = real.isEmpty() ? path : real;
        if (!found.contains(target) && QFileInfo::exists(target)) {
            found.append(target);
        }
    }
    return found;
}

Measurer::Measurer(QObject *parent)
    : QObject(parent)
{
}

void Measurer::measure(const QStringList &paths)
{
    for (const QString &path : paths) {
        queue_.enqueue(path);
    }
    startNext();
}

void Measurer::stop()
{
    stopped_ = true;
    queue_.clear();
    const QList<QProcess *> processes = running_.keys();
    running_.clear();
    for (QProcess *process : processes) {
        disconnect(process, nullptr, this, nullptr);
        process->kill();
        process->waitForFinished(1000);
        process->deleteLater();
    }
}

void Measurer::startNext()
{
    while (!stopped_ && running_.size() < 3 && !queue_.isEmpty()) {
        const QString path = queue_.dequeue();
        auto *process = new QProcess(this);
        process->setProgram(QStringLiteral("du"));
        process->setArguments({QStringLiteral("-sx"), QStringLiteral("-B1"), QStringLiteral("--"), path});
        process->setStandardErrorFile(QProcess::nullDevice());
        running_.insert(process, path);
        connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
                [this, process](int, QProcess::ExitStatus) { finishProcess(process); });
        connect(process, &QProcess::errorOccurred, this, [this, process](QProcess::ProcessError error) {
            if (error == QProcess::FailedToStart) {
                finishProcess(process);
            }
        });
        process->start();
    }
}

void Measurer::finishProcess(QProcess *process)
{
    if (process->property("handled").toBool()) {
        return;
    }
    process->setProperty("handled", true);
    const QString path = running_.take(process);
    qint64 size = -1;
    const QString output = QString::fromLocal8Bit(process->readAllStandardOutput()).trimmed();
    if (!output.isEmpty()) {
        bool ok = false;
        const qint64 value = output.split(QLatin1Char('\t')).value(0).toLongLong(&ok);
        if (ok) {
            size = value;
        }
    }
    process->deleteLater();
    if (!stopped_) {
        emit measured(path, size);
    }
    startNext();
}

FolderScanner::FolderScanner(const QString &path, QObject *parent)
    : QObject(parent)
    , path_(path.endsWith(QLatin1Char('/')) && path.size() > 1 ? path.left(path.size() - 1) : path)
{
}

FolderScanner::~FolderScanner()
{
    stop();
}

void FolderScanner::start()
{
    process_ = new QProcess(this);
    process_->setProgram(QStringLiteral("du"));
    process_->setArguments({QStringLiteral("-a"), QStringLiteral("-x"), QStringLiteral("-0"),
                            QStringLiteral("--max-depth=1"), QStringLiteral("-B1"), QStringLiteral("--time"),
                            QStringLiteral("--time-style=+%s"), QStringLiteral("--"), path_});
    process_->setStandardErrorFile(QProcess::nullDevice());
    connect(process_, &QProcess::readyReadStandardOutput, this, &FolderScanner::readOutput);
    connect(process_, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this](int, QProcess::ExitStatus) { finished(); });
    connect(process_, &QProcess::errorOccurred, this, [this](QProcess::ProcessError error) {
        if (error == QProcess::FailedToStart) {
            finished();
        }
    });
    process_->start();
}

void FolderScanner::stop()
{
    stopped_ = true;
    if (process_ != nullptr && process_->state() != QProcess::NotRunning) {
        disconnect(process_, nullptr, this, nullptr);
        process_->kill();
        process_->waitForFinished(1000);
    }
}

std::optional<FolderEntry> FolderScanner::parse(const QByteArray &record)
{
    const QList<QByteArray> fields = record.split('\t');
    if (fields.size() < 3) {
        return std::nullopt;
    }
    bool okSize = false;
    bool okTime = false;
    const qint64 size = fields.at(0).toLongLong(&okSize);
    const qint64 modified = fields.at(1).toLongLong(&okTime);
    if (!okSize || !okTime) {
        return std::nullopt;
    }
    const QString path = QString::fromLocal8Bit(fields.at(2));
    struct stat info;
    if (::lstat(QFile::encodeName(path).constData(), &info) != 0) {
        return std::nullopt;
    }
    FolderEntry entry;
    entry.path = path;
    entry.name = QFileInfo(path).fileName();
    entry.isFolder = S_ISDIR(info.st_mode);
    entry.readable = !entry.isFolder || access(QFile::encodeName(path).constData(), R_OK | X_OK) == 0;
    entry.modified = modified;
    entry.size = entry.readable ? size : -1;
    if (entry.isFolder && entry.readable && path != path_) {
        QDir directory(path);
        if (directory.entryList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System).isEmpty()) {
            return std::nullopt;
        }
    }
    return entry;
}

void FolderScanner::readOutput()
{
    if (stopped_) {
        return;
    }
    pending_ += process_->readAllStandardOutput();
    const QList<QByteArray> records = pending_.split('\0');
    if (records.isEmpty()) {
        return;
    }
    pending_ = records.last();
    QVector<FolderEntry> batch;
    for (int i = 0; i < records.size() - 1; ++i) {
        const auto entry = parse(records.at(i));
        if (!entry) {
            continue;
        }
        // du -a --max-depth=1 emits the scanned directory itself as its last
        // record. Route it to the total instead of listing it as a row, as the
        // original does; otherwise the view shows a spurious parent row and the
        // real folder total is lost (it never reaches onDone).
        if (entry->path == path_) {
            duTotal_ = entry->size;
        } else {
            batch.append(*entry);
        }
    }
    if (!batch.isEmpty() && !stopped_) {
        emit entriesReady(batch);
    }
}

void FolderScanner::finished()
{
    if (reportedDone_) {
        return;
    }
    reportedDone_ = true;
    QVector<FolderEntry> ready;
    if (!pending_.isEmpty()) {
        const auto entry = parse(pending_);
        if (entry) {
            if (entry->path == path_) {
                duTotal_ = entry->size;
            } else {
                ready.append(*entry);
            }
        }
        pending_.clear();
    }
    if (!stopped_ && !ready.isEmpty()) {
        emit entriesReady(ready);
    }
    if (!stopped_) {
        emit done(duTotal_);
    }
}

int emptyDirectory(const QString &path)
{
    int failures = 0;
    QDir directory(path);
    const QFileInfoList entries =
        directory.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden | QDir::System);
    for (const QFileInfo &entry : entries) {
        bool ok = false;
        if (entry.isDir() && !entry.isSymLink()) {
            ok = QDir(entry.absoluteFilePath()).removeRecursively();
        } else {
            ok = QFile::remove(entry.absoluteFilePath());
        }
        if (!ok) {
            ++failures;
        }
    }
    return failures;
}

QVector<DeleteFailure> deletePaths(const QStringList &paths)
{
    QVector<DeleteFailure> failures;
    for (const QString &path : paths) {
        bool ok = false;
        if (QFileInfo(path).isDir() && !QFileInfo(path).isSymLink()) {
            ok = QDir(path).removeRecursively();
        } else {
            ok = QFile::remove(path);
        }
        if (!ok) {
            failures.append({path, sl::translate("Could not delete it")});
        }
    }
    return failures;
}

QVector<DeleteFailure> moveToTrash(const QStringList &paths)
{
    QVector<DeleteFailure> failures;
    for (const QString &path : paths) {
        if (!QFile::moveToTrash(path)) {
            failures.append({path, sl::translate("Could not move it to the trash")});
        }
    }
    return failures;
}
