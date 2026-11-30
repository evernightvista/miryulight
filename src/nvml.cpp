#include "nvml.h"

#include "platform.h"

#include <dlfcn.h>

#include <algorithm>
#include <cstdlib>
#include <ctime>
#include <mutex>

#include <QSet>

namespace {

constexpr int SUCCESS = 0;
constexpr int ERROR_INSUFFICIENT_SIZE = 7;
constexpr unsigned int TEMPERATURE_GPU = 0;
constexpr int SAMPLES = 128;
constexpr qint64 SAMPLE_AGE = 3000000;
constexpr unsigned long long UNKNOWN_MEMORY = 0xFFFFFFFFFFFFFFFFULL;
constexpr unsigned int STRUCT_VERSION_1 = 1u << 24;

struct Utilization {
    unsigned int gpu;
    unsigned int memory;
};

struct ProcessInfo {
    unsigned int pid;
    unsigned long long memory;
    unsigned int gpuInstance;
    unsigned int computeInstance;
};

struct UsageSample {
    unsigned int pid;
    unsigned long long timestamp;
    unsigned int gpu;
    unsigned int memory;
    unsigned int encoder;
    unsigned int decoder;
};

struct FanSpeedInfo {
    unsigned int version;
    unsigned int fan;
    unsigned int speed;
};

std::mutex nvmlMutex;

} // namespace

struct Nvml::Device {
    void *library = nullptr;
    void *handle = nullptr;
    QString name;
    unsigned int fanCount = 0;

    using GetUtilization = int (*)(void *, Utilization *);
    using GetTemperature = int (*)(void *, unsigned int, unsigned int *);
    using GetFanSpeedRpm = int (*)(void *, FanSpeedInfo *);
    using GetProcessUtilization = int (*)(void *, UsageSample *, unsigned int *, unsigned long long);
    using GetProcesses = int (*)(void *, unsigned int *, ProcessInfo *);

    template <typename Function>
    Function function(const char *name) const
    {
        return reinterpret_cast<Function>(dlsym(library, name));
    }

    void initFanCount()
    {
        using GetNumFans = int (*)(void *, unsigned int *);
        GetNumFans numFans = function<GetNumFans>("nvmlDeviceGetNumFans");
        unsigned int count = 0;
        if (numFans != nullptr && numFans(handle, &count) == SUCCESS) {
            fanCount = count;
            return;
        }
        while (fanCount < 8 && fanSpeed(fanCount).has_value()) {
            ++fanCount;
        }
    }

    std::optional<double> usage() const
    {
        GetUtilization fn = function<GetUtilization>("nvmlDeviceGetUtilizationRates");
        if (fn == nullptr) {
            return std::nullopt;
        }
        Utilization utilization{};
        if (fn(handle, &utilization) != SUCCESS) {
            return std::nullopt;
        }
        return std::max(0.0, std::min(100.0, static_cast<double>(utilization.gpu)));
    }

    std::optional<double> temperature() const
    {
        GetTemperature fn = function<GetTemperature>("nvmlDeviceGetTemperature");
        if (fn == nullptr) {
            return std::nullopt;
        }
        unsigned int value = 0;
        if (fn(handle, TEMPERATURE_GPU, &value) != SUCCESS) {
            return std::nullopt;
        }
        return static_cast<double>(value);
    }

    std::optional<int> fanSpeed(unsigned int index) const
    {
        GetFanSpeedRpm fn = function<GetFanSpeedRpm>("nvmlDeviceGetFanSpeedRPM");
        if (fn == nullptr) {
            return std::nullopt;
        }
        FanSpeedInfo fan{};
        fan.version = static_cast<unsigned int>(sizeof(FanSpeedInfo)) | STRUCT_VERSION_1;
        fan.fan = index;
        if (fn(handle, &fan) != SUCCESS) {
            return std::nullopt;
        }
        return static_cast<int>(fan.speed);
    }

    QVector<std::optional<int>> fanSpeeds() const
    {
        QVector<std::optional<int>> speeds;
        for (unsigned int index = 0; index < fanCount; ++index) {
            speeds.append(fanSpeed(index));
        }
        return speeds;
    }

    QHash<int, std::tuple<double, double, double>> usagePerProcess() const
    {
        GetProcessUtilization fn = function<GetProcessUtilization>("nvmlDeviceGetProcessUtilization");
        if (fn == nullptr) {
            return {};
        }
        int size = SAMPLES;
        unsigned int count = 0;
        QVector<UsageSample> samples(size);
        int result = -1;
        for (int attempt = 0; attempt < 2; ++attempt) {
            count = static_cast<unsigned int>(size);
            samples.fill(UsageSample{});
            result = fn(handle, samples.data(), &count, 0);
            if (result != ERROR_INSUFFICIENT_SIZE) {
                break;
            }
            size = std::max(size, static_cast<int>(count));
            samples.resize(size);
        }
        if (result != SUCCESS) {
            return {};
        }
        const int used = std::min<int>(static_cast<int>(count), size);
        unsigned long long newest = 0;
        for (int i = 0; i < used; ++i) {
            if (samples.at(i).pid) {
                newest = std::max(newest, samples.at(i).timestamp);
            }
        }
        const qint64 now = static_cast<qint64>(std::time(nullptr)) * 1000000;
        const qint64 reference =
            std::llabs(now - static_cast<qint64>(newest)) < SAMPLE_AGE ? now : static_cast<qint64>(newest);
        QHash<int, UsageSample> latest;
        for (int i = 0; i < used; ++i) {
            const UsageSample &sample = samples.at(i);
            if (!sample.pid || static_cast<qint64>(sample.timestamp) < reference - SAMPLE_AGE) {
                continue;
            }
            const int pid = static_cast<int>(sample.pid);
            if (!latest.contains(pid) || sample.timestamp > latest.value(pid).timestamp) {
                latest.insert(pid, sample);
            }
        }
        QHash<int, std::tuple<double, double, double>> found;
        for (auto it = latest.constBegin(); it != latest.constEnd(); ++it) {
            const UsageSample &sample = it.value();
            found.insert(it.key(),
                         std::make_tuple(std::min(100.0, static_cast<double>(sample.gpu)),
                                         std::min(100.0, static_cast<double>(sample.encoder)),
                                         std::min(100.0, static_cast<double>(sample.decoder))));
        }
        return found;
    }

    QHash<int, qint64> processMemory() const
    {
        QHash<int, qint64> memory;
        for (const char *prefix : {"Graphics", "Compute"}) {
            const QString names[2] = {QStringLiteral("nvmlDeviceGet%1RunningProcesses_v2").arg(QString::fromLatin1(prefix)),
                                      QStringLiteral("nvmlDeviceGet%1RunningProcesses").arg(QString::fromLatin1(prefix))};
            bool done = false;
            for (const QString &name : names) {
                const QByteArray nameBytes = name.toLatin1();
                GetProcesses fn = function<GetProcesses>(nameBytes.constData());
                if (fn == nullptr) {
                    continue;
                }
                done = true;
                int size = SAMPLES;
                unsigned int count = 0;
                QVector<ProcessInfo> processes(size);
                int result = -1;
                for (int attempt = 0; attempt < 2; ++attempt) {
                    count = static_cast<unsigned int>(size);
                    processes.fill(ProcessInfo{});
                    result = fn(handle, &count, processes.data());
                    if (result != ERROR_INSUFFICIENT_SIZE) {
                        break;
                    }
                    size = std::max(size, static_cast<int>(count));
                    processes.resize(size);
                }
                if (result == SUCCESS) {
                    const int used = std::min<int>(static_cast<int>(count), size);
                    for (int i = 0; i < used; ++i) {
                        const ProcessInfo &process = processes.at(i);
                        if (process.pid && process.memory < UNKNOWN_MEMORY) {
                            const int pid = static_cast<int>(process.pid);
                            memory[pid] = std::max<qint64>(memory.value(pid), static_cast<qint64>(process.memory));
                        }
                    }
                }
                break;
            }
            if (done) {
                continue;
            }
        }
        return memory;
    }
};

namespace {

std::once_flag loadOnce;
Nvml *nvmlInstance = nullptr;

} // namespace

Nvml *Nvml::instance()
{
    std::call_once(loadOnce, [] {
        void *library = dlopen("libnvidia-ml.so.1", RTLD_NOW | RTLD_GLOBAL);
        if (library == nullptr) {
            return;
        }
        using Init = int (*)();
        Init init = reinterpret_cast<Init>(dlsym(library, "nvmlInit_v2"));
        if (init == nullptr || init() != SUCCESS) {
            dlclose(library);
            return;
        }
        using Shutdown = int (*)();
        Shutdown shutdown = reinterpret_cast<Shutdown>(dlsym(library, "nvmlShutdown"));
        using GetCount = int (*)(unsigned int *);
        GetCount getCount = reinterpret_cast<GetCount>(dlsym(library, "nvmlDeviceGetCount_v2"));
        unsigned int count = 0;
        if (getCount == nullptr || getCount(&count) != SUCCESS) {
            if (shutdown != nullptr) {
                shutdown();
            }
            dlclose(library);
            return;
        }
        auto *nvml = new Nvml(library);
        for (unsigned int index = 0; index < count; ++index) {
            using GetHandle = int (*)(unsigned int, void **);
            GetHandle getHandle = reinterpret_cast<GetHandle>(dlsym(library, "nvmlDeviceGetHandleByIndex_v2"));
            void *handle = nullptr;
            if (getHandle == nullptr || getHandle(index, &handle) != SUCCESS) {
                continue;
            }
            using GetName = int (*)(void *, char *, unsigned int);
            GetName getName = reinterpret_cast<GetName>(dlsym(library, "nvmlDeviceGetName"));
            char name[96] = {};
            if (getName != nullptr) {
                getName(handle, name, sizeof(name));
            }
            auto *device = new Device;
            device->library = library;
            device->handle = handle;
            device->name = QString::fromUtf8(name).trimmed();
            if (device->name.isEmpty()) {
                device->name = sl::translate("Unknown GPU");
            }
            device->initFanCount();
            nvml->devices_.append(device);
        }
        if (!nvml->devices_.isEmpty()) {
            nvmlInstance = nvml;
        } else {
            delete nvml;
            if (shutdown != nullptr) {
                shutdown();
            }
            dlclose(library);
        }
    });
    return nvmlInstance;
}

Nvml::Nvml(void *library)
    : library_(library)
{
}

Nvml::~Nvml()
{
    for (Device *device : devices_) {
        delete device;
    }
}

QVector<QPair<double, QString>> Nvml::usage() const
{
    std::lock_guard<std::mutex> lock(nvmlMutex);
    QVector<QPair<double, QString>> readings;
    for (const Device *device : devices_) {
        const auto value = device->usage();
        if (value) {
            readings.append(qMakePair(*value, device->name));
        }
    }
    return readings;
}

std::optional<double> Nvml::temperature() const
{
    std::lock_guard<std::mutex> lock(nvmlMutex);
    std::optional<double> highest;
    for (const Device *device : devices_) {
        const auto value = device->temperature();
        if (value && (!highest || *value > *highest)) {
            highest = value;
        }
    }
    return highest;
}

QVector<std::optional<int>> Nvml::fanSpeeds() const
{
    std::lock_guard<std::mutex> lock(nvmlMutex);
    QVector<std::optional<int>> speeds;
    for (const Device *device : devices_) {
        speeds += device->fanSpeeds();
    }
    return speeds;
}

QVector<QPair<QString, std::optional<int>>> Nvml::fans() const
{
    const QVector<std::optional<int>> speeds = fanSpeeds();
    QVector<QPair<QString, std::optional<int>>> fans;
    if (speeds.size() == 1) {
        fans.append(qMakePair(sl::translate("GPU"), speeds.at(0)));
        return fans;
    }
    for (int index = 0; index < speeds.size(); ++index) {
        fans.append(qMakePair(QStringLiteral("%1 %2").arg(sl::translate("GPU")).arg(index + 1), speeds.at(index)));
    }
    return fans;
}

QHash<int, NvmlProcessUsage> Nvml::processes() const
{
    std::lock_guard<std::mutex> lock(nvmlMutex);
    QHash<int, std::tuple<double, double, double>> usage;
    QHash<int, qint64> memory;
    for (const Device *device : devices_) {
        const auto deviceUsage = device->usagePerProcess();
        for (auto it = deviceUsage.constBegin(); it != deviceUsage.constEnd(); ++it) {
            if (!usage.contains(it.key())) {
                usage.insert(it.key(), it.value());
            } else {
                auto &old = usage[it.key()];
                old = std::make_tuple(std::max(std::get<0>(old), std::get<0>(it.value())),
                                      std::max(std::get<1>(old), std::get<1>(it.value())),
                                      std::max(std::get<2>(old), std::get<2>(it.value())));
            }
        }
        const auto deviceMemory = device->processMemory();
        for (auto it = deviceMemory.constBegin(); it != deviceMemory.constEnd(); ++it) {
            memory[it.key()] += it.value();
        }
    }
    QHash<int, NvmlProcessUsage> found;
    QSet<int> pids;
    for (auto it = usage.constBegin(); it != usage.constEnd(); ++it) {
        pids.insert(it.key());
    }
    for (auto it = memory.constBegin(); it != memory.constEnd(); ++it) {
        pids.insert(it.key());
    }
    for (int pid : pids) {
        NvmlProcessUsage entry;
        if (usage.contains(pid)) {
            const auto &values = usage[pid];
            entry.gpu = std::get<0>(values);
            entry.encoder = std::get<1>(values);
            entry.decoder = std::get<2>(values);
        }
        entry.memory = memory.value(pid);
        found.insert(pid, entry);
    }
    return found;
}
