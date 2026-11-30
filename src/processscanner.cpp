#include "processscanner.h"

#include "nvml.h"
#include "proc.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QSet>
#include <QThread>
#include <QtConcurrent/QtConcurrentRun>

#include <unistd.h>

#include <chrono>
#include <cmath>

namespace {

constexpr qint64 GAP = 5000000;   // microseconds
constexpr double IDLE_GPU = 0.0;

qint64 nowMicroseconds()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

QStringList readCommandLine(int pid)
{
    QFile file(QStringLiteral("/proc/%1/cmdline").arg(pid));
    if (!file.open(QIODevice::ReadOnly)) {
        return {};
    }
    QByteArray data = file.readAll();
    while (data.endsWith('\0')) {
        data.chop(1);
    }
    if (data.isEmpty()) {
        return {};
    }
    QStringList args;
    for (const QByteArray &part : data.split('\0')) {
        args.append(QString::fromUtf8(part));
    }
    return args;
}

QHash<QString, QString> readFdinfo(int pid, const QString &fd)
{
    QHash<QString, QString> fields;
    QFile file(QStringLiteral("/proc/%1/fdinfo/%2").arg(pid).arg(fd));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return fields;
    }
    const QStringList lines = QString::fromUtf8(file.readAll()).split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const int colon = line.indexOf(QLatin1Char(':'));
        if (colon < 0) {
            continue;
        }
        fields.insert(line.left(colon).trimmed(), line.mid(colon + 1));
    }
    return fields;
}

qint64 unitBytes(const QString &unit)
{
    if (unit == QLatin1String("KiB")) {
        return 1024;
    }
    if (unit == QLatin1String("MiB")) {
        return 1024 * 1024;
    }
    if (unit == QLatin1String("GiB")) {
        return 1024 * 1024 * 1024;
    }
    return 1;
}

} // namespace

ProcessScanner::ProcessScanner(QObject *parent)
    : QObject(parent)
{
    watcher_ = new QFutureWatcher<ScanResult>(this);
    connect(watcher_, &QFutureWatcher<ScanResult>::finished, this, &ProcessScanner::onFinished);
}

QVector<Process> ProcessScanner::scanNow(const ScanFeatures &features)
{
    return build(collect(features));
}

void ProcessScanner::request(const ScanFeatures &features, std::function<void(const QVector<Process> &)> callback)
{
    if (scanning_) {
        queuedFeatures_ = features;
        queuedCallback_ = std::move(callback);
        hasQueued_ = true;
        return;
    }
    start(features, std::move(callback));
}

void ProcessScanner::start(const ScanFeatures &features, std::function<void(const QVector<Process> &)> callback)
{
    scanning_ = true;
    features_ = features;
    callback_ = std::move(callback);
    watcher_->setFuture(QtConcurrent::run([features] { return collect(features); }));
}

void ProcessScanner::onFinished()
{
    const ScanResult result = watcher_->result();
    const QVector<Process> processes = build(result);
    scanning_ = false;
    auto callback = callback_;
    callback_ = nullptr;
    if (callback) {
        callback(processes);
    }
    if (hasQueued_) {
        hasQueued_ = false;
        const ScanFeatures features = queuedFeatures_;
        auto queued = queuedCallback_;
        queuedCallback_ = nullptr;
        start(features, std::move(queued));
    }
}

ScanResult ProcessScanner::collect(const ScanFeatures &features)
{
    ScanResult result;
    result.now = nowMicroseconds();

    const long pageSize = sysconf(_SC_PAGE_SIZE);
    const long ticksPerSecond = sysconf(_SC_CLK_TCK);
    const qint64 startedAt = bootTime();

    QHash<int, NvmlProcessUsage> nvmlGpus;
    if (features.gpu) {
        if (Nvml *nvml = Nvml::instance()) {
            nvmlGpus = nvml->processes();
        }
    }

    const QFileInfoList entries = QDir(QStringLiteral("/proc")).entryInfoList(QDir::Dirs | QDir::NoDotAndDotDot);
    for (const QFileInfo &entry : entries) {
        bool ok = false;
        const int pid = entry.fileName().toInt(&ok);
        if (!ok) {
            continue;
        }
        const auto stat = processStat(pid);
        if (!stat) {
            continue;
        }
        QString name = stat->name;
        const QStringList args = readCommandLine(pid);
        if (!args.isEmpty() && !args.first().isEmpty()) {
            QStringList candidates;
            candidates.append(QFileInfo(args.first()).fileName());
            for (int i = 1; i < args.size(); ++i) {
                if (!args.at(i).startsWith(QLatin1Char('-'))) {
                    candidates.append(QFileInfo(args.at(i)).fileName());
                }
            }
            for (const QString &candidate : candidates) {
                if (candidate.startsWith(name)) {
                    name = candidate;
                    break;
                }
            }
        }

        qint64 resident = 0;
        qint64 shared = 0;
        {
            QFile statm(QStringLiteral("/proc/%1/statm").arg(pid));
            if (statm.open(QIODevice::ReadOnly | QIODevice::Text)) {
                const QStringList fields =
                    QString::fromLatin1(statm.readAll()).split(QLatin1Char(' '), Qt::SkipEmptyParts);
                if (fields.size() >= 3) {
                    resident = fields.at(1).toLongLong();
                    shared = fields.at(2).toLongLong();
                }
            }
        }

        QString executable = QFileInfo(QFile::symLinkTarget(QStringLiteral("/proc/%1/exe").arg(pid))).fileName();
        if (executable.isEmpty()) {
            executable = name;
        }

        qint64 swap = 0;
        if (features.swap) {
            QFile status(QStringLiteral("/proc/%1/status").arg(pid));
            if (status.open(QIODevice::ReadOnly | QIODevice::Text)) {
                const QStringList lines = QString::fromUtf8(status.readAll()).split(QLatin1Char('\n'));
                for (const QString &line : lines) {
                    if (line.startsWith(QLatin1String("VmSwap:"))) {
                        swap = line.split(QLatin1Char(' '), Qt::SkipEmptyParts).value(1).toLongLong() * 1024;
                        break;
                    }
                }
            }
        }

        QString command;
        if (features.command) {
            command = args.join(QLatin1Char(' '));
        }

        QString unit;
        if (features.unit) {
            QFile cgroup(QStringLiteral("/proc/%1/cgroup").arg(pid));
            if (cgroup.open(QIODevice::ReadOnly | QIODevice::Text)) {
                const QStringList lines = QString::fromUtf8(cgroup.readAll()).split(QLatin1Char('\n'));
                for (const QString &raw : lines) {
                    const QString line = raw.trimmed();
                    const QStringList parts = line.split(QLatin1Char(':'), Qt::KeepEmptyParts);
                    if (parts.size() < 3) {
                        continue;
                    }
                    const QString controllers = parts.at(1);
                    if (controllers.isEmpty() || controllers == QLatin1String("name=systemd")) {
                        QStringList names = parts.at(2).split(QLatin1Char('/'), Qt::SkipEmptyParts);
                        for (int i = names.size() - 1; i >= 0; --i) {
                            if (names.at(i).endsWith(QLatin1String(".service"))
                                || names.at(i).endsWith(QLatin1String(".scope"))) {
                                unit = names.at(i);
                                break;
                            }
                        }
                        if (unit.isEmpty()) {
                            unit = names.isEmpty() ? QString() : names.last();
                        }
                        break;
                    }
                }
            }
        }

        qint64 ioRead = -1;
        qint64 ioWrite = -1;
        if (features.io) {
            QFile io(QStringLiteral("/proc/%1/io").arg(pid));
            if (io.open(QIODevice::ReadOnly | QIODevice::Text)) {
                bool haveRead = false;
                bool haveWrite = false;
                const QStringList lines = QString::fromUtf8(io.readAll()).split(QLatin1Char('\n'));
                for (const QString &line : lines) {
                    if (line.startsWith(QLatin1String("read_bytes:"))) {
                        ioRead = line.mid(11).trimmed().toLongLong(&haveRead);
                    } else if (line.startsWith(QLatin1String("write_bytes:"))) {
                        ioWrite = line.mid(12).trimmed().toLongLong(&haveWrite);
                    }
                }
                if (!haveRead || !haveWrite) {
                    ioRead = -1;
                    ioWrite = -1;
                }
            }
        }

        GpuReading gpu;
        if (features.gpu) {
            const QStringList fds = QDir(QStringLiteral("/proc/%1/fd").arg(pid)).entryList(QDir::NoDotAndDotDot);
            if (!QDir(QStringLiteral("/proc/%1/fd").arg(pid)).exists()) {
                // The process is gone or unreadable.
            } else {
                gpu.present = true;
                QSet<QString> clients;
                for (const QString &fd : fds) {
                    const QString link = QFile::symLinkTarget(QStringLiteral("/proc/%1/fd/%2").arg(pid).arg(fd));
                    if (!link.startsWith(QLatin1String("/dev/dri/"))) {
                        continue;
                    }
                    const QHash<QString, QString> fields = readFdinfo(pid, fd);
                    if (fields.isEmpty()) {
                        continue;
                    }
                    const QString client = fields.value(QStringLiteral("drm-driver")) + QLatin1Char('|')
                        + fields.value(QStringLiteral("drm-pdev")) + QLatin1Char('|')
                        + fields.value(QStringLiteral("drm-client-id"));
                    if (clients.contains(client)) {
                        continue;
                    }
                    clients.insert(client);
                    for (auto it = fields.constBegin(); it != fields.constEnd(); ++it) {
                        const QString value = it.value().trimmed();
                        const int space = value.indexOf(QLatin1Char(' '));
                        const QString number = space < 0 ? value : value.left(space);
                        const QString unitName = space < 0 ? QString() : value.mid(space + 1);
                        bool okNumber = false;
                        const qint64 amount = number.toLongLong(&okNumber);
                        if (!okNumber) {
                            continue;
                        }
                        if (it.key().startsWith(QLatin1String("drm-engine-"))) {
                            gpu.engines[it.key().mid(11)] += amount;
                        } else if (it.key() == QLatin1String("drm-memory-vram")
                                   || it.key() == QLatin1String("drm-memory-gtt")) {
                            gpu.videoMemory += amount * unitBytes(unitName);
                        }
                    }
                }
            }
            if (!nvmlGpus.isEmpty() && (!gpu.present || gpu.engines.isEmpty())) {
                const auto values = nvmlGpus.constFind(pid);
                if (values != nvmlGpus.constEnd()) {
                    gpu.present = true;
                    gpu.nvml = true;
                    gpu.nvmlGpu = values->gpu;
                    gpu.nvmlEncoder = values->encoder;
                    gpu.nvmlDecoder = values->decoder;
                    gpu.videoMemory = values->memory;
                }
            }
        }

        FoundProcess found;
        found.pid = pid;
        found.start = stat->startTime;
        found.parent = stat->parentPid;
        found.name = name;
        found.executable = executable;
        found.user = username(entry.ownerId());
        found.uid = entry.ownerId();
        found.state = stat->state;
        found.nice = stat->nice;
        found.ticks = stat->cpuTicks;
        found.cpuTime = ticksPerSecond > 0 ? static_cast<double>(stat->cpuTicks) / ticksPerSecond : 0;
        found.started = ticksPerSecond > 0 ? startedAt + stat->startTime / ticksPerSecond : startedAt;
        found.resident = resident;
        found.shared = shared;
        found.memory = std::max<qint64>(0, resident - shared) * pageSize;
        found.virtualBytes = stat->virtualBytes;
        found.resident = resident * pageSize;
        found.shared = shared * pageSize;
        found.swap = swap;
        found.command = command;
        found.unit = unit;
        found.ioRead = ioRead;
        found.ioWrite = ioWrite;
        found.gpu = gpu;
        result.found.append(found);
    }
    return result;
}

QVector<Process> ProcessScanner::build(const ScanResult &result)
{
    const qint64 now = result.now;
    double elapsed = 1.0;
    if (lastTime_ < 0 || now - lastTime_ > GAP) {
        previousTicks_.clear();
        previousIo_.clear();
        previousEngines_.clear();
        elapsed = 1.0;
    } else {
        elapsed = std::max(0.000001, static_cast<double>(now - lastTime_) / 1000000.0);
    }
    const long ticksPerSecond = sysconf(_SC_CLK_TCK);
    const int processors = std::max(1, static_cast<int>(sysconf(_SC_NPROCESSORS_ONLN)));
    const double wall = elapsed * 1000000000.0;

    QHash<QPair<int, qint64>, qint64> ticksNow;
    QHash<QPair<int, qint64>, QPair<qint64, qint64>> ioNow;
    QHash<QPair<int, qint64>, QHash<QString, qint64>> enginesNow;

    QVector<Process> processes;
    processes.reserve(result.found.size());
    for (const FoundProcess &found : result.found) {
        const QPair<int, qint64> key(found.pid, found.start);
        ticksNow.insert(key, found.ticks);

        Process process;
        process.key = key;
        process.pid = found.pid;
        process.parent = found.parent;
        process.start = found.start;
        process.name = found.name;
        process.executable = found.executable;
        process.user = found.user;
        process.uid = found.uid;
        process.state = found.state;
        process.nice = found.nice;
        process.cpuTime = found.cpuTime;
        process.started = found.started;
        process.memory = found.memory;
        process.virtualBytes = found.virtualBytes;
        process.resident = found.resident;
        process.shared = found.shared;
        process.swap = found.swap;
        process.command = found.command;
        process.unit = found.unit;

        const qint64 previous = previousTicks_.value(key, found.ticks);
        process.cpu = ticksPerSecond > 0
            ? std::max<qint64>(0, found.ticks - previous) / static_cast<double>(ticksPerSecond) / elapsed * 100.0
                / processors
            : 0.0;

        if (found.ioRead >= 0) {
            const QPair<qint64, qint64> current(found.ioRead, found.ioWrite);
            ioNow.insert(key, current);
            const QPair<qint64, qint64> old = previousIo_.value(key, current);
            process.diskRead = std::max<qint64>(0, current.first - old.first) / elapsed;
            process.diskWrite = std::max<qint64>(0, current.second - old.second) / elapsed;
            process.diskReadTotal = current.first;
            process.diskWriteTotal = current.second;
        }

        if (found.gpu.present) {
            if (found.gpu.nvml) {
                process.gpu = found.gpu.nvmlGpu;
                process.videoMemory = found.gpu.videoMemory;
                process.videoEncoder = found.gpu.nvmlEncoder;
                process.videoDecoder = found.gpu.nvmlDecoder;
            } else {
                enginesNow.insert(key, found.gpu.engines);
                const QHash<QString, qint64> old = previousEngines_.value(key, found.gpu.engines);
                QHash<QString, double> busy;
                for (auto it = found.gpu.engines.constBegin(); it != found.gpu.engines.constEnd(); ++it) {
                    const qint64 before = old.value(it.key(), it.value());
                    busy.insert(it.key(), std::min(100.0, std::max<qint64>(0, it.value() - before) / wall * 100.0));
                }
                auto busiest = [&busy](const QStringList &names) {
                    double best = IDLE_GPU;
                    for (const QString &name : names) {
                        best = std::max(best, busy.value(name, 0.0));
                    }
                    return best;
                };
                process.gpu = busiest({QStringLiteral("gfx"), QStringLiteral("render"), QStringLiteral("compute")});
                process.videoMemory = found.gpu.videoMemory;
                process.videoEncoder = busiest({QStringLiteral("enc")});
                process.videoDecoder = busiest({QStringLiteral("dec")});
            }
        }

        processes.append(process);
    }

    previousTicks_ = ticksNow;
    previousIo_ = ioNow;
    previousEngines_ = enginesNow;
    lastTime_ = now;
    return processes;
}
