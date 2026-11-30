#pragma once

#include <QHash>
#include <QPair>
#include <QString>
#include <QStringList>
#include <QVector>
#include <optional>

struct MemoryUsage {
    qint64 used = 0;
    qint64 total = 0;
    qint64 swapUsed = 0;
    qint64 swapTotal = 0;
};

struct CpuTimes {
    qint64 idle = 0;
    qint64 total = 0;
};

struct ProcessStat {
    QString name;
    qint64 cpuTicks = 0;
    qint64 startTime = 0;
    qint64 residentPages = 0;
    QString state;
    int nice = 0;
    qint64 virtualBytes = 0;
    int parentPid = 0;
};

MemoryUsage readMemoryUsage();
CpuTimes readCpuTimes();
QHash<QString, CpuTimes> readCoreTimes();
void readNetworkBytes(qint64 &received, qint64 &sent);
void readDiskBytes(qint64 &read, qint64 &written);

// Temperature chips to read for each kind, with the preferred sensor labels.
QHash<QString, QHash<QString, QStringList>> temperatureChips();
std::optional<double> readTemperature(const QStringList &paths);
QVector<std::optional<int>> readFans(const QVector<QPair<QString, QString>> &fans);

std::optional<ProcessStat> processStat(int pid);
qint64 bootTime();
QString username(unsigned int uid);
QString gpuName(const QString &path);

QString readText(const QString &path);
bool readText(const QString &path, QString *text);
