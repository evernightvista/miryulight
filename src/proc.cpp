#include "proc.h"

#include "platform.h"

#include <QDir>
#include <QFile>
#include <QFileInfo>
#include <QRegularExpression>
#include <QSet>

#include <pwd.h>
#include <unistd.h>

#include <algorithm>

QString readText(const QString &path)
{
    QString text;
    readText(path, &text);
    return text;
}

bool readText(const QString &path, QString *text)
{
    QFile file(path);
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return false;
    }
    *text = QString::fromUtf8(file.readAll()).trimmed();
    return true;
}

MemoryUsage readMemoryUsage()
{
    MemoryUsage usage;
    QFile file(QStringLiteral("/proc/meminfo"));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return usage;
    }
    QHash<QString, qint64> info;
    const QList<QByteArray> lines = file.readAll().split('\n');
    for (const QByteArray &line : lines) {
        const int colon = line.indexOf(':');
        if (colon < 0) {
            continue;
        }
        const QString key = QString::fromLatin1(line.left(colon));
        const QByteArray rest = line.mid(colon + 1).trimmed();
        bool ok = false;
        const qint64 value = rest.split(' ').value(0).toLongLong(&ok);
        if (ok) {
            info.insert(key, value * 1024);
        }
    }
    usage.total = info.value(QStringLiteral("MemTotal"));
    usage.used = std::max<qint64>(0, usage.total - info.value(QStringLiteral("MemAvailable")));
    usage.swapTotal = info.value(QStringLiteral("SwapTotal"));
    usage.swapUsed = std::max<qint64>(0, usage.swapTotal - info.value(QStringLiteral("SwapFree")));
    return usage;
}

CpuTimes readCpuTimes()
{
    CpuTimes times;
    QFile file(QStringLiteral("/proc/stat"));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return times;
    }
    const QStringList lines = QString::fromLatin1(file.readAll()).split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        if (!line.startsWith(QLatin1String("cpu "))) {
            continue;
        }
        const QStringList fields = line.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        QVector<qint64> values;
        for (int i = 1; i < fields.size() && i < 9; ++i) {
            values.append(fields.at(i).toLongLong());
        }
        if (values.size() < 5) {
            break;
        }
        times.idle = values.at(3) + values.at(4);
        times.total = 0;
        for (qint64 value : values) {
            times.total += value;
        }
        break;
    }
    return times;
}

QHash<QString, CpuTimes> readCoreTimes()
{
    QHash<QString, CpuTimes> cores;
    QFile file(QStringLiteral("/proc/stat"));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return cores;
    }
    const QStringList lines = QString::fromLatin1(file.readAll()).split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const QStringList fields = line.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        if (fields.isEmpty()) {
            continue;
        }
        const QString name = fields.at(0);
        if (!name.startsWith(QLatin1String("cpu")) || name.size() <= 3) {
            continue;
        }
        bool ok = false;
        name.mid(3).toInt(&ok);
        if (!ok) {
            continue;
        }
        QVector<qint64> values;
        for (int i = 1; i < fields.size() && i < 9; ++i) {
            values.append(fields.at(i).toLongLong());
        }
        if (values.size() < 5) {
            continue;
        }
        CpuTimes times;
        times.idle = values.at(3) + values.at(4);
        times.total = 0;
        for (qint64 value : values) {
            times.total += value;
        }
        cores.insert(name, times);
    }
    return cores;
}

void readNetworkBytes(qint64 &received, qint64 &sent)
{
    received = 0;
    sent = 0;
    QFile file(QStringLiteral("/proc/net/dev"));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return;
    }
    QStringList lines = QString::fromLatin1(file.readAll()).split(QLatin1Char('\n'));
    lines = lines.mid(2);
    for (const QString &line : lines) {
        const int colon = line.indexOf(QLatin1Char(':'));
        if (colon < 0) {
            continue;
        }
        if (line.left(colon).trimmed() == QLatin1String("lo")) {
            continue;
        }
        const QStringList fields = line.mid(colon + 1).split(QLatin1Char(' '), Qt::SkipEmptyParts);
        if (fields.size() < 9) {
            continue;
        }
        received += fields.at(0).toLongLong();
        sent += fields.at(8).toLongLong();
    }
}

static const QStringList &ignoredDisks()
{
    static const QStringList ignored = {
        QStringLiteral("loop"), QStringLiteral("ram"), QStringLiteral("zram"), QStringLiteral("dm-"),
        QStringLiteral("md"),   QStringLiteral("sr"),  QStringLiteral("fd"),   QStringLiteral("nbd")};
    return ignored;
}

void readDiskBytes(qint64 &read, qint64 &written)
{
    read = 0;
    written = 0;
    QFile file(QStringLiteral("/proc/diskstats"));
    if (!file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        return;
    }
    const QStringList lines = QString::fromLatin1(file.readAll()).split(QLatin1Char('\n'));
    for (const QString &line : lines) {
        const QStringList fields = line.split(QLatin1Char(' '), Qt::SkipEmptyParts);
        if (fields.size() < 10) {
            continue;
        }
        const QString name = fields.at(2);
        bool ignored = false;
        for (const QString &prefix : ignoredDisks()) {
            if (name.startsWith(prefix)) {
                ignored = true;
                break;
            }
        }
        if (ignored || !QFileInfo(QStringLiteral("/sys/block/") + name).isDir()) {
            continue;
        }
        read += fields.at(5).toLongLong() * 512;
        written += fields.at(9).toLongLong() * 512;
    }
}

QHash<QString, QHash<QString, QStringList>> temperatureChips()
{
    QHash<QString, QHash<QString, QStringList>> chips;
    chips.insert(QStringLiteral("cpu"),
                 {{QStringLiteral("coretemp"), {QStringLiteral("Package id 0")}},
                  {QStringLiteral("k10temp"), {QStringLiteral("Tdie"), QStringLiteral("Tctl")}},
                  {QStringLiteral("zenpower"), {QStringLiteral("Tdie")}}});
    chips.insert(QStringLiteral("gpu"),
                 {{QStringLiteral("amdgpu"), {QStringLiteral("edge")}},
                  {QStringLiteral("i915"), {}},
                  {QStringLiteral("nouveau"), {}},
                  {QStringLiteral("radeon"), {}},
                  {QStringLiteral("xe"), {}}});
    chips.insert(QStringLiteral("disk"),
                 {{QStringLiteral("nvme"), {QStringLiteral("Composite")}}, {QStringLiteral("drivetemp"), {}}});
    return chips;
}

std::optional<double> readTemperature(const QStringList &paths)
{
    std::optional<double> highest;
    for (const QString &path : paths) {
        QString text;
        if (!readText(path, &text)) {
            continue;
        }
        bool ok = false;
        const double value = text.toLongLong(&ok) / 1000.0;
        if (!ok) {
            continue;
        }
        if (!highest || value > *highest) {
            highest = value;
        }
    }
    return highest;
}

QVector<std::optional<int>> readFans(const QVector<QPair<QString, QString>> &fans)
{
    QVector<std::optional<int>> speeds;
    speeds.reserve(fans.size());
    for (const auto &fan : fans) {
        QString text;
        bool ok = false;
        int value = 0;
        if (readText(fan.second, &text)) {
            value = text.toInt(&ok);
        }
        speeds.append(ok ? std::optional<int>(value) : std::nullopt);
    }
    return speeds;
}

std::optional<ProcessStat> processStat(int pid)
{
    QFile file(QStringLiteral("/proc/%1/stat").arg(pid));
    if (!file.open(QIODevice::ReadOnly)) {
        return std::nullopt;
    }
    const QString line = QString::fromUtf8(file.readAll());
    const int open = line.indexOf(QLatin1Char('('));
    const int close = line.lastIndexOf(QLatin1Char(')'));
    if (open < 0 || close <= open) {
        return std::nullopt;
    }
    ProcessStat stat;
    stat.name = line.mid(open + 1, close - open - 1);
    const QStringList fields = line.mid(close + 2).split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (fields.size() < 22) {
        return std::nullopt;
    }
    stat.state = fields.at(0);
    stat.parentPid = fields.at(1).toInt();
    stat.cpuTicks = fields.at(11).toLongLong() + fields.at(12).toLongLong();
    stat.nice = fields.at(16).toInt();
    stat.startTime = fields.at(19).toLongLong();
    stat.virtualBytes = fields.at(20).toLongLong();
    stat.residentPages = std::max<qint64>(0, fields.at(21).toLongLong());
    return stat;
}

qint64 bootTime()
{
    static qint64 cached = -1;
    if (cached >= 0) {
        return cached;
    }
    QFile file(QStringLiteral("/proc/stat"));
    if (file.open(QIODevice::ReadOnly | QIODevice::Text)) {
        const QStringList lines = QString::fromLatin1(file.readAll()).split(QLatin1Char('\n'));
        for (const QString &line : lines) {
            if (line.startsWith(QLatin1String("btime "))) {
                cached = line.split(QLatin1Char(' '), Qt::SkipEmptyParts).value(1).toLongLong();
                return cached;
            }
        }
    }
    cached = 0;
    return cached;
}

QString username(unsigned int uid)
{
    struct passwd pwd;
    struct passwd *result = nullptr;
    char buffer[4096];
    if (getpwuid_r(uid, &pwd, buffer, sizeof(buffer), &result) == 0 && result != nullptr) {
        return QString::fromLocal8Bit(result->pw_name);
    }
    return QString::number(uid);
}

QString gpuName(const QString &path)
{
    static QHash<QString, QString> cache;
    const auto known = cache.constFind(path);
    if (known != cache.constEnd()) {
        return known.value();
    }
    QString name;
    int vendor = -1;
    int device = -1;
    int revision = -1;
    bool ok = true;
    for (const QString &field : {QStringLiteral("vendor"), QStringLiteral("device"), QStringLiteral("revision")}) {
        QString text;
        if (!readText(path + QLatin1Char('/') + field, &text)) {
            ok = false;
            break;
        }
        bool parsed = false;
        const int value = text.toInt(&parsed, 16);
        if (!parsed) {
            ok = false;
            break;
        }
        if (field == QLatin1String("vendor")) {
            vendor = value;
        } else if (field == QLatin1String("device")) {
            device = value;
        } else {
            revision = value;
        }
    }
    if (ok && vendor == 0x1002) {
        QFile ids(QStringLiteral("/usr/share/libdrm/amdgpu.ids"));
        if (ids.open(QIODevice::ReadOnly | QIODevice::Text)) {
            while (!ids.atEnd()) {
                const QString line = QString::fromUtf8(ids.readLine()).trimmed();
                if (line.isEmpty() || line.startsWith(QLatin1Char('#'))) {
                    continue;
                }
                const QStringList fields = line.split(QLatin1Char(','), Qt::KeepEmptyParts);
                if (fields.size() < 3) {
                    continue;
                }
                bool okDevice = false;
                bool okRevision = false;
                const int chip = fields.at(0).trimmed().toInt(&okDevice, 16);
                const int rev = fields.at(1).trimmed().toInt(&okRevision, 16);
                if (okDevice && okRevision && chip == device && rev == revision) {
                    name = fields.at(2).trimmed();
                    break;
                }
            }
        }
    }
    if (name.isEmpty() && ok) {
        for (const QString &file : {QStringLiteral("/usr/share/hwdata/pci.ids"),
                                    QStringLiteral("/usr/share/misc/pci.ids")}) {
            QFile ids(file);
            if (!ids.open(QIODevice::ReadOnly | QIODevice::Text)) {
                continue;
            }
            int currentVendor = -1;
            while (!ids.atEnd()) {
                const QString line = QString::fromUtf8(ids.readLine());
                if (line.startsWith(QLatin1Char('\t'))) {
                    if (line.startsWith(QLatin1String("\t\t"))) {
                        continue;
                    }
                    if (currentVendor != vendor) {
                        continue;
                    }
                    const QStringList fields = line.trimmed().split(QLatin1Char(' '), Qt::SkipEmptyParts);
                    if (fields.isEmpty()) {
                        continue;
                    }
                    bool parsed = false;
                    const int chip = fields.at(0).toInt(&parsed, 16);
                    if (parsed && chip == device) {
                        name = fields.size() >= 2 ? fields.mid(1).join(QLatin1Char(' '))
                                                  : sl::translate("Unknown GPU");
                        break;
                    }
                } else {
                    const QStringList fields = line.split(QLatin1Char(' '), Qt::SkipEmptyParts);
                    if (fields.isEmpty() || fields.at(0).size() != 4) {
                        currentVendor = -1;
                        continue;
                    }
                    bool parsed = false;
                    const int value = fields.at(0).toInt(&parsed, 16);
                    currentVendor = parsed ? value : -1;
                }
            }
            if (!name.isEmpty()) {
                break;
            }
        }
    }
    if (name.isEmpty()) {
        name = sl::translate("Unknown GPU");
    }
    cache.insert(path, name);
    return name;
}
