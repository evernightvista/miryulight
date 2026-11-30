#pragma once

#include <QFutureWatcher>
#include <QHash>
#include <QPair>
#include <QString>
#include <QVector>

#include <functional>

struct Process {
    QPair<int, qint64> key;   // PID and start time, stable while the process runs
    int pid = 0;
    int parent = 0;
    qint64 start = 0;
    QString name;
    QString executable;
    QString user;
    unsigned int uid = 0;
    QString state;
    int nice = 0;
    double cpu = 0;
    double cpuTime = 0;
    qint64 started = 0;
    qint64 memory = 0;
    qint64 virtualBytes = 0;
    qint64 resident = 0;
    qint64 shared = 0;
    qint64 swap = 0;
    QString command;
    QString unit;
    double diskRead = -1;
    double diskWrite = -1;
    qint64 diskReadTotal = -1;
    qint64 diskWriteTotal = -1;
    double gpu = -1;
    qint64 videoMemory = -1;
    double videoEncoder = -1;
    double videoDecoder = -1;
};

struct ScanFeatures {
    bool command = false;
    bool unit = false;
    bool io = false;
    bool swap = false;
    bool gpu = false;
};

struct GpuReading {
    bool present = false;
    bool nvml = false;
    QHash<QString, qint64> engines;
    qint64 videoMemory = 0;
    double nvmlGpu = 0;
    double nvmlEncoder = 0;
    double nvmlDecoder = 0;
};

struct FoundProcess {
    int pid = 0;
    qint64 start = 0;
    int parent = 0;
    QString name;
    QString executable;
    QString user;
    unsigned int uid = 0;
    QString state;
    int nice = 0;
    qint64 ticks = 0;
    double cpuTime = 0;
    qint64 started = 0;
    qint64 memory = 0;
    qint64 virtualBytes = 0;
    qint64 resident = 0;
    qint64 shared = 0;
    qint64 swap = 0;
    QString command;
    QString unit;
    qint64 ioRead = -1;
    qint64 ioWrite = -1;
    GpuReading gpu;
};

struct ScanResult {
    qint64 now = 0;
    QVector<FoundProcess> found;
};

class ProcessScanner : public QObject
{
    Q_OBJECT
public:
    explicit ProcessScanner(QObject *parent = nullptr);

    QVector<Process> scanNow(const ScanFeatures &features);
    void request(const ScanFeatures &features, std::function<void(const QVector<Process> &)> callback);

private:
    static ScanResult collect(const ScanFeatures &features);
    QVector<Process> build(const ScanResult &result);
    void start(const ScanFeatures &features, std::function<void(const QVector<Process> &)> callback);
    void onFinished();

    bool scanning_ = false;
    bool hasQueued_ = false;
    ScanFeatures queuedFeatures_;
    std::function<void(const QVector<Process> &)> queuedCallback_;

    ScanFeatures features_;
    std::function<void(const QVector<Process> &)> callback_;
    QFutureWatcher<ScanResult> *watcher_ = nullptr;

    qint64 lastTime_ = -1;
    QHash<QPair<int, qint64>, qint64> previousTicks_;
    QHash<QPair<int, qint64>, QPair<qint64, qint64>> previousIo_;
    QHash<QPair<int, qint64>, QHash<QString, qint64>> previousEngines_;
};
