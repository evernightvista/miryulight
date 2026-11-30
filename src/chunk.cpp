#include "chunk.h"

#include "disk.h"
#include "format.h"
#include "pages/storagepage.h"
#include "platform.h"

#include <QDesktopServices>
#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QProcess>
#include <QRegularExpression>
#include <QStandardPaths>
#include <QUrl>

#include <unistd.h>

void Chunk::click(StoragePage *page)
{
    if (page != nullptr) {
        page->browse(this);
    }
}

std::optional<QString> Chunk::displaySize(qint64 size, const QStringList &paths) const
{
    Q_UNUSED(paths);
    if (size >= minimum) {
        return formatSize(size);
    }
    return std::nullopt;
}

std::optional<CleanupAction> Chunk::cleanupAction(qint64 size, const QStringList &paths) const
{
    Q_UNUSED(size);
    Q_UNUSED(paths);
    return std::nullopt;
}

ChunkView *Chunk::createView(StoragePage *page, std::function<void()> leave)
{
    Q_UNUSED(page);
    Q_UNUSED(leave);
    return nullptr;
}

Cache::Cache()
{
    key = QStringLiteral("cache");
    name = sl::translate("Cache");
    icon = QStringLiteral("edit-clear-all");
    color = QStringLiteral("#D95930");
}

QStringList Cache::detect(const QStringList &taken)
{
    Q_UNUSED(taken);
    return {QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation)};
}

std::optional<CleanupAction> Cache::cleanupAction(qint64 size, const QStringList &paths) const
{
    Q_UNUSED(paths);
    if (size < MINIMUM_SHOWN) {
        return std::nullopt;
    }
    CleanupAction action;
    action.label = sl::translate("Clear Cache…");
    action.question = sl::translate("Clear the cache?");
    action.warning = sl::translate(
                         "%1 of temporary files will be deleted. Programs can be slower the first time they start "
                         "afterwards.")
                         .arg(formatSize(size));
    action.button = sl::translate("Clear Cache");
    const QString cache = QStandardPaths::writableLocation(QStandardPaths::GenericCacheLocation);
    action.action = [cache] { return emptyDirectory(cache); };
    return action;
}

TempFiles::TempFiles()
{
    key = QStringLiteral("temp");
    name = sl::translate("Temp files");
    icon = QStringLiteral("text-x-generic");
    color = QStringLiteral("#8080B2");
    minimum = MINIMUM_SYSTEM;
}

QStringList TempFiles::detect(const QStringList &taken)
{
    Q_UNUSED(taken);
    return {QStringLiteral("/tmp"), QStringLiteral("/var/tmp")};
}

void TempFiles::click(StoragePage *page)
{
    Q_UNUSED(page);
}

SystemCache::SystemCache()
{
    key = QStringLiteral("syscache");
    name = sl::translate("System cache");
    icon = QStringLiteral("emblem-system");
    color = QStringLiteral("#99804C");
    minimum = MINIMUM_SYSTEM;
}

QStringList SystemCache::detect(const QStringList &taken)
{
    Q_UNUSED(taken);
    return {QStringLiteral("/var/cache")};
}

Logs::Logs()
{
    key = QStringLiteral("logs");
    name = sl::translate("Log files");
    icon = QStringLiteral("view-list-details");
    color = QStringLiteral("#668C99");
    minimum = MINIMUM_SYSTEM;
}

QStringList Logs::detect(const QStringList &taken)
{
    Q_UNUSED(taken);
    return {QStringLiteral("/var/log")};
}

Folder::Folder(const QString &path, const QString &folderName, bool isFolder)
    : isFolder_(isFolder)
{
    key = path;
    name = folderName;
    icon = isFolder ? QStringLiteral("folder") : QStringLiteral("application-document");
    if (isFolder) {
        paths = {path};
    }
}

QStringList Folder::detect(const QStringList &taken)
{
    Q_UNUSED(taken);
    return paths;
}

void Folder::click(StoragePage *page)
{
    if (isFolder_ && page != nullptr) {
        page->browse(this);
    }
}

Other::Other()
{
    key = QStringLiteral("other");
    name = sl::translate("Other");
    icon = QStringLiteral("drive-harddisk-system");
    color = QStringLiteral("#5E5E59");
}

QStringList Other::detect(const QStringList &taken)
{
    Q_UNUSED(taken);
    return {};
}

void Other::click(StoragePage *page)
{
    Q_UNUSED(page);
}

Hidden::Hidden()
{
    key = QStringLiteral("hidden");
    name = sl::translate("Hidden files");
    icon = QStringLiteral("folder");
    color = QStringLiteral("#8C8C85");
    root = QDir::homePath();
}

QStringList Hidden::detect(const QStringList &taken)
{
    excluded_ = taken;
    return {};
}

void Hidden::click(StoragePage *page)
{
    if (page != nullptr) {
        page->browse(this, true, excluded_);
    }
}

Personal::Personal()
{
    key = QStringLiteral("personal");
    name = sl::translate("Personal files");
    icon = QStringLiteral("folder-documents");
    color = QStringLiteral("#8078DE");
    root = QDir::homePath();
}

QStringList Personal::detect(const QStringList &taken)
{
    QStringList real;
    for (const QString &path : taken) {
        real.append(QFileInfo(path).canonicalFilePath().isEmpty() ? path : QFileInfo(path).canonicalFilePath());
    }
    QDir home(root);
    QFileInfoList entries = home.entryInfoList(QDir::AllEntries | QDir::NoDotAndDotDot | QDir::Hidden,
                                               QDir::Name);
    QStringList kept;
    for (const QFileInfo &entry : entries) {
        if (entry.fileName().startsWith(QLatin1Char('.')) || entry.isSymLink()) {
            continue;
        }
        const QString path = entry.absoluteFilePath();
        bool skip = false;
        for (const QString &other : real) {
            if (path == other || path.startsWith(other + QLatin1Char('/'))
                || other.startsWith(path + QLatin1Char('/'))) {
                skip = true;
                break;
            }
        }
        if (!skip) {
            kept.append(path);
        }
    }
    return kept;
}

void Personal::click(StoragePage *page)
{
    if (page != nullptr) {
        page->browse(this, false);
    }
}

Snapshots::Snapshots()
{
    key = QStringLiteral("snapshots");
    name = sl::translate("System Snapshots");
    icon = QStringLiteral("document-open-recent");
    color = QStringLiteral("#739ECF");
}

QStringList Snapshots::detect(const QStringList &taken)
{
    Q_UNUSED(taken);
    QStringList found;
    for (const Mount &mount : readMounts()) {
        const QString real = QFileInfo(mount.path + QLatin1String("/timeshift")).canonicalFilePath();
        if (!real.isEmpty() && QFileInfo(real).isDir() && !found.contains(real)) {
            found.append(real);
        }
    }
    return found;
}

Swap::Swap()
{
    key = QStringLiteral("swap");
    name = sl::translate("Swap");
    icon = QStringLiteral("media-flash");
    color = QStringLiteral("#B26666");
    minimum = MINIMUM_SYSTEM;
}

QStringList Swap::detect(const QStringList &taken)
{
    Q_UNUSED(taken);
    QStringList files;
    QFile file(QStringLiteral("/proc/swaps"));
    if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
        if (!lines.isEmpty()) {
            lines.removeFirst();
        }
        // /proc/swaps is TAB-separated, so split on any whitespace like the original Python str.split().
        const QRegularExpression whitespace(QStringLiteral("\\s+"));
        for (const QString &line : lines) {
            const QStringList fields = line.split(whitespace, Qt::SkipEmptyParts);
            if (fields.size() > 1 && fields.at(1) == QLatin1String("file")) {
                const QString real = QFileInfo(decodeMountPath(fields.at(0))).canonicalFilePath();
                if (!real.isEmpty()) {
                    files.append(real);
                }
            }
        }
    }
    QStringList found;
    for (const QString &path : files) {
        if (QFileInfo(path).isFile()) {
            found.append(path);
        }
    }
    return found;
}

void Swap::click(StoragePage *page)
{
    Q_UNUSED(page);
}

Trash::Trash()
{
    key = QStringLiteral("trash");
    name = sl::translate("Trash");
    icon = QStringLiteral("user-trash");
    color = QStringLiteral("#D4547D");
    alwaysListed = true;
}

QStringList Trash::detect(const QStringList &taken)
{
    Q_UNUSED(taken);
    QStringList folders;
    folders.append(QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QLatin1String("/Trash"));
    const uid_t uid = getuid();
    for (const Mount &mount : readMounts()) {
        folders.append(mount.path + QStringLiteral("/.Trash-%1").arg(uid));
        folders.append(mount.path + QStringLiteral("/.Trash/%1").arg(uid));
    }
    QStringList found;
    for (const QString &path : folders) {
        const QString real = QFileInfo(path).canonicalFilePath();
        if (!real.isEmpty() && QFileInfo(real).isDir() && !found.contains(real)) {
            found.append(real);
        }
    }
    return found;
}

bool Trash::holdsFiles(const QStringList &folders)
{
    for (const QString &path : folders) {
        const QStringList files = QDir(path + QLatin1String("/files")).entryList(QDir::AllEntries | QDir::NoDotAndDotDot);
        if (!files.isEmpty()) {
            return true;
        }
    }
    return false;
}

std::optional<QString> Trash::displaySize(qint64 size, const QStringList &paths) const
{
    if (holdsFiles(paths)) {
        return formatSize(size);
    }
    return sl::translateC("trash", "Empty");
}

std::optional<CleanupAction> Trash::cleanupAction(qint64 size, const QStringList &paths) const
{
    if (!holdsFiles(paths)) {
        return std::nullopt;
    }
    CleanupAction action;
    action.label = sl::translate("Empty Trash…");
    action.question = sl::translate("Empty the trash?");
    action.warning = sl::translate("%1 will be deleted for good.").arg(formatSize(size));
    action.button = sl::translate("Empty Trash");
    action.action = [paths] {
        int failures = 0;
        for (const QString &trash : paths) {
            for (const QString &name : {QStringLiteral("files"), QStringLiteral("info")}) {
                if (QFileInfo(trash + QLatin1Char('/') + name).isDir()) {
                    failures += emptyDirectory(trash + QLatin1Char('/') + name);
                }
            }
            QFile::remove(trash + QLatin1String("/directorysizes"));
        }
        return failures;
    };
    return action;
}

void Trash::click(StoragePage *page)
{
    Q_UNUSED(page);
    QDesktopServices::openUrl(QUrl(QStringLiteral("trash:///")));
}

Flatpak::Flatpak()
{
    key = QStringLiteral("flatpak");
    name = sl::translate("Flatpak");
    icon = QStringLiteral("package-x-generic");
    color = QStringLiteral("#1C9E75");
}

QStringList Flatpak::detect(const QStringList &taken)
{
    Q_UNUSED(taken);
    return {QDir::homePath() + QLatin1String("/.var/app"),
            QStandardPaths::writableLocation(QStandardPaths::GenericDataLocation) + QLatin1String("/flatpak"),
            QStringLiteral("/var/lib/flatpak")};
}

Steam::Steam()
{
    key = QStringLiteral("steam");
    name = sl::translate("Steam");
    icon = QStringLiteral("applications-games");
    color = QStringLiteral("#388ADE");
}

QStringList Steam::detect(const QStringList &taken)
{
    Q_UNUSED(taken);
    return steamFolders();
}

void Snapshots::click(StoragePage *page)
{
    if (page == nullptr) {
        return;
    }
    for (const QString &program : {QStringLiteral("timeshift-gtk"), QStringLiteral("timeshift")}) {
        const QString executable = QStandardPaths::findExecutable(program);
        if (!executable.isEmpty()) {
            QProcess::startDetached(executable, {});
            return;
        }
    }
    page->browse(this);
}

void Flatpak::click(StoragePage *page)
{
    if (page != nullptr && flatpakAvailable()) {
        page->showView(this);
    }
}

void Steam::click(StoragePage *page)
{
    if (page != nullptr) {
        page->showView(this);
    }
}
