#pragma once

#include <QHash>
#include <QPair>
#include <QString>
#include <QVector>
#include <optional>

struct NvmlProcessUsage {
    double gpu = 0.0;
    qint64 memory = 0;
    double encoder = 0.0;
    double decoder = 0.0;
};

// Reads information from NVIDIA GPUs through NVML. Returns no data when the
// library is missing or the driver is not loaded. Every call is guarded by an
// internal mutex because the process scanner runs in a worker thread.
class Nvml
{
public:
    static Nvml *instance();

    QVector<QPair<double, QString>> usage() const;
    std::optional<double> temperature() const;
    QVector<QPair<QString, std::optional<int>>> fans() const;
    QVector<std::optional<int>> fanSpeeds() const;
    QHash<int, NvmlProcessUsage> processes() const;

private:
    struct Device;
    explicit Nvml(void *library);
    ~Nvml();

    void *library_ = nullptr;
    QVector<Device *> devices_;
};
