#include "pages/batterypage.h"

#include "format.h"
#include "graphs.h"

#include <QComboBox>
#include <QDateTime>
#include <QDBusArgument>
#include <QDBusConnection>
#include <QDBusInterface>
#include <QDBusMessage>
#include <QDBusObjectPath>
#include <QFont>
#include <QFutureWatcher>
#include <QGridLayout>
#include <QHBoxLayout>
#include <QIcon>
#include <QLabel>
#include <QMenu>
#include <QProgressBar>
#include <QRegularExpression>
#include <QTimer>
#include <QToolButton>
#include <QVBoxLayout>
#include <QWidgetAction>
#include <QtConcurrent/QtConcurrentRun>

#include <algorithm>
#include <chrono>
#include <cmath>

struct DeviceInfo {
    QString path;
    bool isPresent = false;
    uint kind = 0;
    QString model;
    QString vendor;
    QString iconName;
    double percentage = 0;
    uint state = 0;
    uint timeToEmpty = 0;
    uint timeToFull = 0;
    uint technology = 0;
    double energy = 0;
    double energyFull = 0;
    double capacity = 0;
    double energyRate = 0;
    double voltage = 0;
    uint chargeCycles = 0;
    double temperature = 0;
};

namespace {

constexpr int DISCHARGING = 0;
constexpr int CHARGING = 1;
constexpr int IDLE = 2;
constexpr int HISTORY_POINTS = 150;
constexpr int HISTORY_LOOKBACK = 2;
constexpr int HISTORY_RELOAD_SECONDS = 30;
constexpr double MINIMUM_POWER = 1;
constexpr uint KIND_UNKNOWN = 0;
constexpr uint KIND_LINE_POWER = 1;
constexpr uint KIND_BATTERY = 2;
constexpr uint KIND_MONITOR = 4;

qint64 nowMicroseconds()
{
    return std::chrono::duration_cast<std::chrono::microseconds>(
               std::chrono::steady_clock::now().time_since_epoch())
        .count();
}

struct HistoryItem {
    qint64 time = 0;
    double value = 0;
    uint state = 0;
};

// UPower exposes "Devices" and "EnumerateDevices()" as D-Bus type "ao", which
// Qt maps to QList<QDBusObjectPath> rather than QStringList.
QStringList objectPaths(const QVariant &value)
{
    const QList<QDBusObjectPath> objects = value.value<QList<QDBusObjectPath>>();
    if (!objects.isEmpty()) {
        QStringList paths;
        paths.reserve(objects.size());
        for (const QDBusObjectPath &object : objects) {
            paths.append(object.path());
        }
        return paths;
    }
    if (value.metaType() == QMetaType::fromType<QDBusArgument>()) {
        QDBusArgument argument = value.value<QDBusArgument>();
        QStringList paths;
        argument.beginArray();
        while (!argument.atEnd()) {
            QDBusObjectPath object;
            argument >> object;
            paths.append(object.path());
        }
        argument.endArray();
        return paths;
    }
    return value.toStringList();
}

QHash<uint, QString> kindNames()
{
    return {
        {2, sl::translate("Battery")},
        {3, sl::translate("Uninterruptible Power Supply")},
        {5, sl::translate("Mouse")},
        {6, sl::translate("Keyboard")},
        {12, sl::translate("Game Controller")},
        {8, sl::translate("Phone")},
        {10, sl::translate("Tablet")},
        {13, sl::translate("Pen")},
        {14, sl::translate("Touchpad")},
        {17, sl::translate("Headset")},
        {19, sl::translate("Headphones")},
        {18, sl::translate("Speakers")},
        {9, sl::translate("Media Player")},
        {7, sl::translate("Personal Digital Assistant")},
        {11, sl::translate("Computer")},
        {22, sl::translate("Remote Control")},
    };
}

QString stateName(uint state)
{
    switch (state) {
    case 1:
        return sl::translate("Charging");
    case 2:
        return sl::translate("Discharging");
    case 3:
        return sl::translateC("battery state", "Empty");
    case 4:
        return sl::translate("Fully charged");
    case 5:
        return sl::translate("Waiting to charge");
    case 6:
        return sl::translate("Waiting to discharge");
    default:
        return {};
    }
}

QString technologyName(uint technology)
{
    switch (technology) {
    case 1:
        return sl::translate("Lithium Ion");
    case 2:
        return sl::translate("Lithium Polymer");
    case 3:
        return sl::translate("Lithium Iron Phosphate");
    case 4:
        return sl::translate("Lead acid");
    case 5:
        return sl::translate("Nickel Cadmium");
    case 6:
        return sl::translate("Nickel metal hydride");
    default:
        return {};
    }
}

QString formatDuration(qint64 seconds)
{
    qint64 minutes = std::max<qint64>(1, qRound(static_cast<double>(seconds) / 60.0));
    const qint64 hours = minutes / 60;
    minutes %= 60;
    QStringList parts;
    if (hours > 0) {
        parts.append(sl::translateN("%1 hour", "%1 hours", hours).arg(hours));
    }
    if (minutes > 0) {
        parts.append(sl::translateN("%1 minute", "%1 minutes", minutes).arg(minutes));
    }
    return parts.join(QLatin1Char(' '));
}

struct SpanInfo {
    const char *key;
    int seconds;
    int divisions;
    const char *title;
};

QVector<SpanInfo> spans()
{
    return {
        {"30m", 1800, 6, QT_TR_NOOP("30 minutes")},
        {"3h", 10800, 6, QT_TR_NOOP("3 hours")},
        {"8h", 28800, 8, QT_TR_NOOP("8 hours")},
        {"1d", 86400, 12, QT_TR_NOOP("1 day")},
        {"1w", 604800, 7, QT_TR_NOOP("1 week")},
    };
}

QString iconNameFor(const DeviceInfo &device)
{
    QString name = device.kind == KIND_BATTERY ? device.iconName : QStringLiteral("battery-symbolic");
    if (name.isEmpty()) {
        name = QStringLiteral("battery-symbolic");
    }
    if (QIcon::hasThemeIcon(QStringLiteral("xsi-") + name)) {
        return QStringLiteral("xsi-") + name;
    }
    if (QIcon::hasThemeIcon(name)) {
        return name;
    }
    if (QIcon::hasThemeIcon(QStringLiteral("battery"))) {
        return QStringLiteral("battery");
    }
    return name;
}

QString deviceName(const DeviceInfo &device, int batteryCount)
{
    const auto kinds = kindNames();
    QString name = kinds.value(device.kind, device.model.isEmpty() ? sl::translate("Battery") : device.model);
    if (device.kind != KIND_BATTERY) {
        name = device.model.isEmpty() ? name : device.model;
    } else if (!device.model.isEmpty() && batteryCount > 1) {
        name = QStringLiteral("%1 (%2)").arg(name, device.model);
    }
    return name;
}

} // namespace

class HistoryGraph : public Graph
{
public:
    HistoryGraph()
        : Graph({{sl::translate("Discharging"), QColor(QStringLiteral("#3373D9")), true},
                 {sl::translate("Charging"), QColor(QStringLiteral("#1A8C52"))},
                 {sl::translateC("battery history", "Idle"), QColor(QStringLiteral("#8C8C8C"))}})
    {
        holdToNow_ = false;
        setMinimumHeight(160);
        span_ = 10800;
        divisions_ = 6;
    }

    QString kind = QStringLiteral("charge");

protected:
    double axisMaximum() const override
    {
        if (kind == QLatin1String("charge")) {
            return 100.0;
        }
        return niceMaximum(largestSample(), MINIMUM_POWER);
    }

    QString formatTick(double value) const override
    {
        if (kind == QLatin1String("charge")) {
            return QStringLiteral("%1%").arg(qRound(value));
        }
        return QStringLiteral("%1 W").arg(formatDecimal(value));
    }

    QString formatAge(int seconds) const override
    {
        if (seconds % 86400 == 0) {
            return sl::translate("%1 d").arg(seconds / 86400);
        }
        if (seconds >= 3600) {
            QString value = formatDecimal(seconds / 3600.0);
            value.remove(QRegularExpression(QStringLiteral("[.,]0(?=\\D|$)")));
            return sl::translate("%1 h").arg(value);
        }
        return sl::translate("%1 min").arg(qRound(static_cast<double>(seconds) / 60.0));
    }
};

PowerMonitor::PowerMonitor(QObject *parent)
    : QObject(parent)
{
    QDBusConnection bus = QDBusConnection::systemBus();
    bus.connect(QStringLiteral("org.freedesktop.UPower"), QStringLiteral("/org/freedesktop/UPower"),
                QStringLiteral("org.freedesktop.UPower"), QStringLiteral("DeviceAdded"), this,
                SLOT(onDeviceListChanged()));
    bus.connect(QStringLiteral("org.freedesktop.UPower"), QStringLiteral("/org/freedesktop/UPower"),
                QStringLiteral("org.freedesktop.UPower"), QStringLiteral("DeviceRemoved"), this,
                SLOT(onDeviceListChanged()));
    // Re-scan periodically so the page appears even if UPower was not ready when the
    // application started (the first synchronous query would then have been empty).
    scanTimer_ = new QTimer(this);
    scanTimer_->setInterval(5000);
    connect(scanTimer_, &QTimer::timeout, this, &PowerMonitor::refresh);
    scanTimer_->start();

    watcher_ = new QFutureWatcher<QStringList>(this);
    connect(watcher_, &QFutureWatcher<QStringList>::finished, this, &PowerMonitor::scanFinished);
    refresh();
}

QStringList PowerMonitor::readDevices()
{
    QDBusInterface manager(QStringLiteral("org.freedesktop.UPower"), QStringLiteral("/org/freedesktop/UPower"),
                           QStringLiteral("org.freedesktop.UPower"), QDBusConnection::systemBus());
    QVariant devices = manager.property("Devices");
    QStringList paths = objectPaths(devices);
    if (paths.isEmpty()) {
        QDBusMessage call = QDBusMessage::createMethodCall(
            QStringLiteral("org.freedesktop.UPower"), QStringLiteral("/org/freedesktop/UPower"),
            QStringLiteral("org.freedesktop.UPower"), QStringLiteral("EnumerateDevices"));
        const QDBusMessage reply = QDBusConnection::systemBus().call(call, QDBus::Block, 1000);
        if (reply.type() == QDBusMessage::ReplyMessage && !reply.arguments().isEmpty()) {
            paths = objectPaths(reply.arguments().first());
        }
    }

    struct Entry {
        bool isBattery;
        QString model;
        QString path;
    };
    QVector<Entry> entries;
    for (const QString &path : paths) {
        QDBusInterface device(QStringLiteral("org.freedesktop.UPower"), path,
                              QStringLiteral("org.freedesktop.UPower.Device"), QDBusConnection::systemBus());
        if (!device.isValid()) {
            continue;
        }
        const bool present = device.property("IsPresent").toBool();
        const uint kind = device.property("Type").toUInt();
        if (!present || kind == KIND_LINE_POWER || kind == KIND_UNKNOWN || kind == KIND_MONITOR) {
            continue;
        }
        entries.append({kind == KIND_BATTERY, device.property("Model").toString(), path});
    }
    std::sort(entries.begin(), entries.end(), [](const Entry &a, const Entry &b) {
        if (a.isBattery != b.isBattery) {
            return a.isBattery;
        }
        return a.model < b.model;
    });
    QStringList found;
    for (const Entry &entry : entries) {
        found.append(entry.path);
    }
    return found;
}

void PowerMonitor::refresh()
{
    if (watcher_->isRunning()) {
        return;
    }
    // Talking to UPower can block for a while when the service is not running
    // yet and the bus has to activate it. Query it in a worker thread so the
    // first frame is never delayed by D-Bus; the result is compared on the GUI
    // thread once the scan finishes.
    watcher_->setFuture(QtConcurrent::run(&PowerMonitor::readDevices));
}

void PowerMonitor::scanFinished()
{
    const QStringList found = watcher_->result();
    if (found != devices_) {
        devices_ = found;
        emit devicesChanged();
    }
}

void PowerMonitor::onDeviceListChanged()
{
    refresh();
}

BatteryPage::BatteryPage(sl::Settings *settings, QWidget *parent)
    : QWidget(parent)
    , settings_(settings)
{
    monitor_ = new PowerMonitor(this);
    connect(monitor_, &PowerMonitor::devicesChanged, this, [this] {
        setDevices(monitor_->devices());
        emit devicesChanged();
    });

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(12);

    auto *top = new QWidget;
    auto *topLayout = new QHBoxLayout(top);
    topLayout->setContentsMargins(0, 0, 0, 0);
    topLayout->setSpacing(12);

    iconLabel_ = new QLabel;
    iconLabel_->setFixedSize(48, 48);
    iconLabel_->setAlignment(Qt::AlignCenter);
    topLayout->addWidget(iconLabel_, 0);

    nameLabel_ = new QLabel;
    QFont nameFont = nameLabel_->font();
    nameFont.setPointSizeF(nameFont.pointSizeF() * 1.4);
    nameFont.setBold(true);
    nameLabel_->setFont(nameFont);
    nameLabel_->setSizePolicy(QSizePolicy::Ignored, QSizePolicy::Preferred);
    topLayout->addWidget(nameLabel_, 1);

    percentageLabel_ = new QLabel;
    QFont percentFont = percentageLabel_->font();
    percentFont.setPointSizeF(percentFont.pointSizeF() * 1.4);
    percentFont.setBold(true);
    percentageLabel_->setFont(percentFont);
    topLayout->addWidget(percentageLabel_, 0);

    detailsButton_ = new QToolButton;
    detailsButton_->setIcon(sl::themedIcon(QStringLiteral("dialog-information"), QStyle::SP_MessageBoxInformation));
    detailsButton_->setToolTip(sl::translate("Details"));
    detailsButton_->setPopupMode(QToolButton::InstantPopup);
    auto *detailsMenu = new QMenu(detailsButton_);
    auto *detailsWidget = new QWidget;
    auto *detailsGrid = new QGridLayout(detailsWidget);
    detailsGrid->setContentsMargins(12, 12, 12, 12);
    detailsGrid->setHorizontalSpacing(24);
    detailsGrid->setVerticalSpacing(4);
    const QVector<QPair<QString, QString>> specs = {
        {QStringLiteral("vendor"), sl::translate("Vendor")},
        {QStringLiteral("model"), sl::translate("Model")},
        {QStringLiteral("technology"), sl::translate("Technology")},
        {QStringLiteral("energy"), sl::translate("Energy")},
        {QStringLiteral("energy-full"), sl::translate("Energy when full")},
        {QStringLiteral("capacity"), sl::translate("Health")},
        {QStringLiteral("rate"), sl::translate("Power")},
        {QStringLiteral("voltage"), sl::translate("Voltage")},
        {QStringLiteral("charge-cycles"), sl::translate("Charge cycles")},
        {QStringLiteral("temperature"), sl::translate("Temperature")},
    };
    for (int row = 0; row < specs.size(); ++row) {
        auto *title = new QLabel(specs.at(row).second);
        title->setStyleSheet(QStringLiteral("color: palette(mid);"));
        auto *value = new QLabel;
        title->setVisible(false);
        value->setVisible(false);
        detailsGrid->addWidget(title, row, 0);
        detailsGrid->addWidget(value, row, 1);
        rows_.insert(specs.at(row).first, qMakePair(title, value));
    }
    auto *action = new QWidgetAction(detailsMenu);
    action->setDefaultWidget(detailsWidget);
    detailsMenu->addAction(action);
    detailsButton_->setMenu(detailsMenu);
    topLayout->addWidget(detailsButton_, 0);
    layout->addWidget(top, 0);

    level_ = new QProgressBar;
    level_->setRange(0, 100);
    level_->setTextVisible(false);
    level_->setFixedHeight(8);
    layout->addWidget(level_, 0);

    statusLabel_ = new QLabel;
    statusLabel_->setWordWrap(true);
    statusLabel_->setVisible(false);
    layout->addWidget(statusLabel_, 0);

    graph_ = new HistoryGraph;
    graph_->setVisible(false);
    layout->addWidget(graph_, 1);

    layout->addWidget(buildLegend(3, 24,
                                  {{QColor(QStringLiteral("#3373D9")), sl::translate("Discharging"), true},
                                   {QColor(QStringLiteral("#1A8C52")), sl::translate("Charging")},
                                   {QColor(QStringLiteral("#8C8C8C")), sl::translateC("battery history", "Idle")}},
                                  nullptr),
                      0);

    noHistory_ = new QLabel(sl::translate("No history is available for this device yet"));
    noHistory_->setStyleSheet(QStringLiteral("color: palette(mid);"));
    noHistory_->setVisible(false);
    layout->addWidget(noHistory_, 0);

    auto *controls = new QWidget;
    auto *controlsLayout = new QHBoxLayout(controls);
    controlsLayout->setContentsMargins(0, 0, 0, 0);
    controlsLayout->setSpacing(12);

    deviceCombo_ = new QComboBox;
    deviceCombo_->setSizeAdjustPolicy(QComboBox::AdjustToMinimumContentsLengthWithIcon);
    controlsLayout->addWidget(deviceCombo_, 1);

    kindCombo_ = new QComboBox;
    kindCombo_->addItem(sl::translate("Charge"), QStringLiteral("charge"));
    kindCombo_->addItem(sl::translate("Power"), QStringLiteral("rate"));
    const int kindIndex = kindCombo_->findData(
        settings_->string(QStringLiteral("Battery"), QStringLiteral("history-type"), QStringLiteral("charge")));
    kindCombo_->setCurrentIndex(kindIndex >= 0 ? kindIndex : 0);
    controlsLayout->addWidget(kindCombo_, 0);

    spanCombo_ = new QComboBox;
    for (const SpanInfo &span : spans()) {
        spanCombo_->addItem(sl::translate(span.title), QString::fromLatin1(span.key));
    }
    const int spanIndex = spanCombo_->findData(
        settings_->string(QStringLiteral("Battery"), QStringLiteral("history-span"), QStringLiteral("3h")));
    spanCombo_->setCurrentIndex(spanIndex >= 0 ? spanIndex : 1);
    controlsLayout->addWidget(spanCombo_, 0);

    layout->addWidget(controls, 0);

    connect(deviceCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        if (index < 0 || index >= devices_.size()) {
            return;
        }
        devicePath_ = devices_.at(index);
        updateDetails();
        loadHistory();
    });
    connect(kindCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this] { onHistoryChoiceChanged(); });
    connect(spanCombo_, QOverload<int>::of(&QComboBox::currentIndexChanged), this,
            [this] { onHistoryChoiceChanged(); });

    if (monitor_->devices().isEmpty()) {
        setDevices({});
    } else {
        setDevices(monitor_->devices());
    }
}

DeviceInfo BatteryPage::readDevice(const QString &path) const
{
    DeviceInfo info;
    info.path = path;
    auto *self = const_cast<BatteryPage *>(this);
    auto it = self->interfaces_.find(path);
    if (it == self->interfaces_.end()) {
        auto *interface = new QDBusInterface(QStringLiteral("org.freedesktop.UPower"), path,
                                             QStringLiteral("org.freedesktop.UPower.Device"),
                                             QDBusConnection::systemBus(), self);
        it = self->interfaces_.insert(path, interface);
    }
    QDBusInterface *interface = it.value();
    if (!interface->isValid()) {
        return info;
    }
    auto value = [interface](const char *name) { return interface->property(name); };
    info.isPresent = value("IsPresent").toBool();
    info.kind = value("Type").toUInt();
    if (!info.isPresent) {
        return info;
    }
    info.model = value("Model").toString();
    info.vendor = value("Vendor").toString();
    info.iconName = value("IconName").toString();
    info.percentage = value("Percentage").toDouble();
    info.state = value("State").toUInt();
    info.timeToEmpty = value("TimeToEmpty").toUInt();
    info.timeToFull = value("TimeToFull").toUInt();
    info.technology = value("Technology").toUInt();
    info.energy = value("Energy").toDouble();
    info.energyFull = value("EnergyFull").toDouble();
    info.capacity = value("Capacity").toDouble();
    info.energyRate = value("EnergyRate").toDouble();
    info.voltage = value("Voltage").toDouble();
    info.chargeCycles = value("ChargeCycles").toUInt();
    info.temperature = value("Temperature").toDouble();
    return info;
}

void BatteryPage::setDevices(const QStringList &devices)
{
    const QString previous = devicePath_;
    devices_ = devices;
    deviceCombo_->blockSignals(true);
    deviceCombo_->clear();
    int batteryCount = 0;
    for (const QString &path : devices_) {
        const DeviceInfo info = readDevice(path);
        if (info.kind == KIND_BATTERY) {
            ++batteryCount;
        }
    }
    for (const QString &path : devices_) {
        const DeviceInfo info = readDevice(path);
        const QString name = deviceName(info, batteryCount);
        const QIcon icon = sl::themedIcon(iconNameFor(info), QStyle::SP_ComputerIcon);
        deviceCombo_->addItem(icon, QStringLiteral("%1   %2%").arg(name).arg(qRound(info.percentage)),
                              path);
    }
    int index = devices_.indexOf(previous);
    if (index < 0 && !devices_.isEmpty()) {
        index = 0;
    }
    deviceCombo_->setCurrentIndex(index);
    deviceCombo_->setVisible(devices_.size() > 1);
    deviceCombo_->blockSignals(false);
    if (index >= 0) {
        devicePath_ = devices_.at(index);
        updateRows();
        updateDetails();
        loadHistory();
    } else {
        devicePath_.clear();
        iconLabel_->clear();
        nameLabel_->clear();
        percentageLabel_->clear();
        statusLabel_->setVisible(false);
        graph_->setVisible(false);
        noHistory_->setVisible(false);
    }
}

void BatteryPage::updateRows()
{
    if (deviceCombo_->count() != devices_.size()) {
        return;
    }
    int batteryCount = 0;
    for (const QString &path : devices_) {
        if (readDevice(path).kind == KIND_BATTERY) {
            ++batteryCount;
        }
    }
    deviceCombo_->blockSignals(true);
    for (int index = 0; index < devices_.size(); ++index) {
        const DeviceInfo info = readDevice(devices_.at(index));
        const QString name = deviceName(info, batteryCount);
        deviceCombo_->setItemIcon(index, sl::themedIcon(iconNameFor(info), QStyle::SP_ComputerIcon));
        deviceCombo_->setItemText(index, QStringLiteral("%1   %2%").arg(name).arg(qRound(info.percentage)));
        deviceCombo_->setItemData(index, devices_.at(index), Qt::UserRole);
        deviceCombo_->setItemData(index, name, Qt::ToolTipRole);
    }
    deviceCombo_->blockSignals(false);
}

void BatteryPage::showRow(const QString &name, const QString &text)
{
    const auto row = rows_.constFind(name);
    if (row == rows_.constEnd()) {
        return;
    }
    const bool visible = !text.isEmpty();
    if (visible) {
        row.value().second->setText(text);
    }
    row.value().first->setVisible(visible);
    row.value().second->setVisible(visible);
}

void BatteryPage::updateDetails()
{
    if (devicePath_.isEmpty()) {
        return;
    }
    const DeviceInfo device = readDevice(devicePath_);
    int batteryCount = 0;
    for (const QString &path : devices_) {
        if (readDevice(path).kind == KIND_BATTERY) {
            ++batteryCount;
        }
    }
    const QString name = deviceName(device, batteryCount);
    iconLabel_->setPixmap(sl::themedIcon(iconNameFor(device), QStyle::SP_ComputerIcon).pixmap(48, 48));
    nameLabel_->setText(name);
    nameLabel_->setToolTip(name);
    percentageLabel_->setText(QStringLiteral("%1%").arg(qRound(device.percentage)));
    level_->setValue(qRound(device.percentage));

    QString status = stateName(device.state);
    if ((device.state == 2 || device.state == 6) && device.timeToEmpty > 0) {
        status = sl::translate("%1, %2 remaining").arg(status, formatDuration(device.timeToEmpty));
    } else if (device.state == 1 && device.timeToFull > 0) {
        status = sl::translate("%1, %2 until full").arg(status, formatDuration(device.timeToFull));
    }
    statusLabel_->setText(status);
    statusLabel_->setVisible(!status.isEmpty());

    showRow(QStringLiteral("vendor"), device.vendor);
    showRow(QStringLiteral("model"), device.model);
    showRow(QStringLiteral("technology"), technologyName(device.technology));
    showRow(QStringLiteral("energy"), device.energy > 0 ? formatNumber(device.energy, QStringLiteral("Wh")) : QString());
    showRow(QStringLiteral("energy-full"),
            device.energyFull > 0 ? formatNumber(device.energyFull, QStringLiteral("Wh")) : QString());
    showRow(QStringLiteral("capacity"),
            device.capacity > 0 ? formatNumber(device.capacity, QStringLiteral("%")) : QString());
    showRow(QStringLiteral("rate"),
            device.energyRate > 0 ? formatNumber(device.energyRate, QStringLiteral("W")) : QString());
    showRow(QStringLiteral("voltage"),
            device.voltage > 0 ? formatNumber(device.voltage, QStringLiteral("V")) : QString());
    showRow(QStringLiteral("charge-cycles"),
            device.chargeCycles > 0 ? QString::number(device.chargeCycles) : QString());
    showRow(QStringLiteral("temperature"),
            device.temperature > 0 ? formatNumber(device.temperature, QStringLiteral("°C")) : QString());
}

QString BatteryPage::formatNumber(double value, const QString &unit) const
{
    QString text = formatDecimal(value);
    text.remove(QRegularExpression(QStringLiteral("[.,]0(?=\\D|$)")));
    return text + QChar(0x00a0) + unit;
}

void BatteryPage::onHistoryChoiceChanged()
{
    if (kindCombo_->currentIndex() < 0 || spanCombo_->currentIndex() < 0) {
        return;
    }
    settings_->setString(QStringLiteral("Battery"), QStringLiteral("history-type"),
                         kindCombo_->currentData().toString());
    settings_->setString(QStringLiteral("Battery"), QStringLiteral("history-span"),
                         spanCombo_->currentData().toString());
    loadHistory();
}

void BatteryPage::loadHistory()
{
    if (devicePath_.isEmpty()) {
        return;
    }
    const QString kind = kindCombo_->currentData().toString();
    const QString spanKey = spanCombo_->currentData().toString();
    SpanInfo span{nullptr, 10800, 6, nullptr};
    for (const SpanInfo &candidate : spans()) {
        if (spanKey == QLatin1String(candidate.key)) {
            span = candidate;
            break;
        }
    }

    graph_->kind = kind;
    graph_->setSpan(span.seconds);
    graph_->setDivisions(span.divisions);
    graph_->setTickOptions(kind == QLatin1String("charge") ? QVector<int>{5, 2, 1} : QVector<int>{2, 1});

    QDBusMessage call = QDBusMessage::createMethodCall(
        QStringLiteral("org.freedesktop.UPower"), devicePath_, QStringLiteral("org.freedesktop.UPower.Device"),
        QStringLiteral("GetHistory"));
    call << kind << static_cast<uint>(span.seconds * HISTORY_LOOKBACK)
         << static_cast<uint>(HISTORY_POINTS * HISTORY_LOOKBACK);
    const QDBusMessage reply = QDBusConnection::systemBus().call(call, QDBus::Block, 2000);

    QVector<HistoryItem> items;
    if (reply.type() == QDBusMessage::ReplyMessage && !reply.arguments().isEmpty()) {
        const QDBusArgument argument = reply.arguments().first().value<QDBusArgument>();
        argument.beginArray();
        while (!argument.atEnd()) {
            argument.beginStructure();
            uint time = 0;
            uint state = 0;
            double value = 0;
            argument >> time >> value >> state;
            argument.endStructure();
            items.append({static_cast<qint64>(time), value, state});
        }
        argument.endArray();
    }

    if (items.isEmpty()) {
        graph_->setFixedSamples({});
        graph_->setVisible(false);
        noHistory_->setVisible(true);
        historyLoaded_ = nowMicroseconds();
        return;
    }

    std::sort(items.begin(), items.end(), [](const HistoryItem &a, const HistoryItem &b) {
        return a.time < b.time;
    });
    const qint64 now = nowMicroseconds();
    const qint64 nowEpoch = QDateTime::currentSecsSinceEpoch();
    QVector<QPair<qint64, QVector<std::optional<double>>>> samples;
    int previous = -1;
    for (const HistoryItem &item : items) {
        if (item.state == 0) {
            continue;
        }
        int index = IDLE;
        if (item.state == 2 || item.state == 6 || item.state == 3) {
            index = DISCHARGING;
        } else if (item.state == 1 || item.state == 5) {
            index = CHARGING;
        }
        QVector<std::optional<double>> values(3);
        values[index] = item.value;
        if (previous >= 0 && previous != index) {
            values[previous] = item.value;
        }
        samples.append(qMakePair(now - (nowEpoch - item.time) * 1000000, values));
        previous = index;
    }
    const qint64 first = now - static_cast<qint64>(span.seconds) * 1000000;
    while (samples.size() > 1 && samples.at(1).first <= first) {
        samples.removeFirst();
    }
    if (!samples.isEmpty()) {
        samples.append(qMakePair(now, samples.last().second));
    }
    graph_->setFixedSamples(samples);
    graph_->setVisible(true);
    noHistory_->setVisible(false);
    historyLoaded_ = nowMicroseconds();
}

void BatteryPage::refresh()
{
    if (devices_.isEmpty()) {
        return;
    }
    updateRows();
    updateDetails();
    if (nowMicroseconds() - historyLoaded_ > HISTORY_RELOAD_SECONDS * 1000000LL) {
        loadHistory();
    }
}
