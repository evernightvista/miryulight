#include "pages/appspage.h"

#include "format.h"
#include "proc.h"

#include <QAction>
#include <QColor>
#include <QComboBox>
#include <QDir>
#include <QDirIterator>
#include <QFile>
#include <QFileInfo>
#include <QFont>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLineEdit>
#include <QMenu>
#include <QPalette>
#include <QPushButton>
#include <QRegularExpression>
#include <QSet>
#include <QSortFilterProxyModel>
#include <QStandardPaths>
#include <QStandardItemModel>
#include <QStyle>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

#include <sys/syscall.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <algorithm>
#include <functional>
#include <signal.h>

namespace {

enum Roles {
    SortRole = Qt::UserRole + 1,
    IdRole,
    PausedRole,
    CountRole,
    StoppedRole,
};

struct AppColumn {
    QString key;
    QString title;
    QString kind;
    bool shown;
};

QVector<AppColumn> appColumns()
{
    return {
        {QStringLiteral("name"), sl::translate("Name"), QStringLiteral("text"), true},
        {QStringLiteral("processes"), sl::translate("Processes"), QStringLiteral("number"), true},
        {QStringLiteral("started"), sl::translate("Started"), QStringLiteral("time"), false},
        {QStringLiteral("cpu"), sl::translate("CPU"), QStringLiteral("percent"), true},
        {QStringLiteral("cpu-time"), sl::translate("CPU Time"), QStringLiteral("duration"), false},
        {QStringLiteral("memory"), sl::translate("Memory"), QStringLiteral("size"), true},
        {QStringLiteral("swap"), sl::translate("Swap"), QStringLiteral("total"), false},
        {QStringLiteral("disk-read"), sl::translate("Disk Read"), QStringLiteral("rate"), false},
        {QStringLiteral("disk-write"), sl::translate("Disk Write"), QStringLiteral("rate"), false},
        {QStringLiteral("disk-read-total"), sl::translate("Disk Read Total"), QStringLiteral("total"), false},
        {QStringLiteral("disk-write-total"), sl::translate("Disk Write Total"), QStringLiteral("total"), false},
        {QStringLiteral("gpu"), sl::translate("GPU"), QStringLiteral("gpu"), false},
        {QStringLiteral("video-memory"), sl::translate("Video Memory"), QStringLiteral("total"), false},
        {QStringLiteral("video-encoder"), sl::translate("Video Encoder"), QStringLiteral("gpu"), false},
        {QStringLiteral("video-decoder"), sl::translate("Video Decoder"), QStringLiteral("gpu"), false},
    };
}

const QSet<QString> &genericPrograms()
{
    static const QSet<QString> programs = {
        QStringLiteral("env"),    QStringLiteral("sh"),     QStringLiteral("bash"),   QStringLiteral("dash"),
        QStringLiteral("zsh"),    QStringLiteral("fish"),   QStringLiteral("python"), QStringLiteral("python3"),
        QStringLiteral("perl"),   QStringLiteral("ruby"),   QStringLiteral("node"),   QStringLiteral("java"),
        QStringLiteral("flatpak"), QStringLiteral("snap"),  QStringLiteral("gtk-launch"), QStringLiteral("gio"),
        QStringLiteral("xdg-open"), QStringLiteral("sudo"), QStringLiteral("pkexec"), QStringLiteral("wine"),
        QStringLiteral("electron")};
    return programs;
}

QString unescapeUnit(const QString &unit)
{
    static const QRegularExpression pattern(QStringLiteral("\\\\x([0-9a-f]{2})"));
    QString result = unit;
    QRegularExpressionMatchIterator it = pattern.globalMatch(unit);
    QString output;
    int last = 0;
    while (it.hasNext()) {
        const QRegularExpressionMatch match = it.next();
        output += unit.mid(last, match.capturedStart() - last);
        output += QChar(match.captured(1).toInt(nullptr, 16));
        last = match.capturedEnd();
    }
    output += unit.mid(last);
    return output;
}

QString desktopId(const QString &file, const QString &directory)
{
    QString relative = QDir(directory).relativeFilePath(file);
    if (relative.endsWith(QLatin1String(".desktop"))) {
        relative.chop(8);
    }
    relative.replace(QLatin1Char('/'), QLatin1Char('-'));
    return relative;
}

QString programOf(const QString &exec)
{
    QString text = exec;
    text.remove(QRegularExpression(QStringLiteral("%[a-zA-Z]")));
    const QStringList parts = text.split(QLatin1Char(' '), Qt::SkipEmptyParts);
    if (parts.isEmpty()) {
        return {};
    }
    QString program = parts.first();
    if (program.startsWith(QLatin1Char('"')) && program.endsWith(QLatin1Char('"'))) {
        program = program.mid(1, program.size() - 2);
    }
    return QFileInfo(program).fileName();
}

struct AppActionSpec {
    int signal = 0;
    QString label;
    QString question;
    QString warning;
    QString button;
    QString error;
};

QHash<QString, AppActionSpec> appActionSpecs()
{
    return {
        {QStringLiteral("end"),
         {SIGTERM, sl::translate("End Application"), sl::translate("End \"%1\"?"),
          sl::translate("All its processes will be asked to quit. They may lose unsaved work."),
          sl::translate("End Application"), sl::translate("Could not end the application")}},
        {QStringLiteral("kill"),
         {SIGKILL, sl::translate("Kill Application"), sl::translate("Kill \"%1\"?"),
          sl::translate("All its processes will stop immediately. Unsaved work may be lost."),
          sl::translate("Kill Application"), sl::translate("Could not kill the application")}},
        {QStringLiteral("stop"),
         {SIGSTOP, sl::translate("Stop Application"), QString(), QString(), QString(),
          sl::translate("Could not stop the application")}},
        {QStringLiteral("continue"),
         {SIGCONT, sl::translate("Continue Application"), QString(), QString(), QString(),
          sl::translate("Could not continue the application")}},
    };
}

class AppsFilterProxy : public QSortFilterProxyModel
{
public:
    using QSortFilterProxyModel::QSortFilterProxyModel;

    void refilter() { invalidateFilter(); }

    QString search;

protected:
    bool filterAcceptsRow(int row, const QModelIndex &parent) const override
    {
        if (search.isEmpty()) {
            return true;
        }
        const QModelIndex index = sourceModel()->index(row, 0, parent);
        return index.data(Qt::DisplayRole).toString().toCaseFolded().contains(search);
    }
};

QVariant appRawValue(const QString &key, const AppsPage::AppRow &row)
{
    if (key == QLatin1String("name")) {
        return row.name;
    }
    if (key == QLatin1String("processes")) {
        return row.processes;
    }
    if (key == QLatin1String("started")) {
        return row.started;
    }
    if (key == QLatin1String("cpu")) {
        return row.cpu;
    }
    if (key == QLatin1String("cpu-time")) {
        return row.cpuTime;
    }
    if (key == QLatin1String("memory")) {
        return row.memory;
    }
    if (key == QLatin1String("swap")) {
        return row.swap;
    }
    if (key == QLatin1String("disk-read")) {
        return row.diskRead;
    }
    if (key == QLatin1String("disk-write")) {
        return row.diskWrite;
    }
    if (key == QLatin1String("disk-read-total")) {
        return row.diskReadTotal;
    }
    if (key == QLatin1String("disk-write-total")) {
        return row.diskWriteTotal;
    }
    if (key == QLatin1String("gpu")) {
        return row.gpu;
    }
    if (key == QLatin1String("video-memory")) {
        return row.videoMemory;
    }
    if (key == QLatin1String("video-encoder")) {
        return row.videoEncoder;
    }
    if (key == QLatin1String("video-decoder")) {
        return row.videoDecoder;
    }
    return {};
}

} // namespace

Catalog::Catalog()
{
    QStringList directories = QStandardPaths::standardLocations(QStandardPaths::ApplicationsLocation);
    directories.append(QDir::homePath() + QLatin1String("/.local/share/flatpak/exports/share/applications"));
    directories.append(QStringLiteral("/var/lib/flatpak/exports/share/applications"));

    for (const QString &directory : directories) {
        if (!QDir(directory).exists()) {
            continue;
        }
        QDirIterator iterator(directory, {QStringLiteral("*.desktop")}, QDir::Files,
                              QDirIterator::Subdirectories);
        while (iterator.hasNext()) {
            const QString file = iterator.next();
            QFile source(file);
            if (!source.open(QIODevice::ReadOnly | QIODevice::Text)) {
                continue;
            }
            bool inMain = false;
            bool visible = true;
            bool hidden = false;
            QString type;
            QString name;
            QString icon;
            QString exec;
            while (!source.atEnd()) {
                const QString line = QString::fromUtf8(source.readLine()).trimmed();
                if (line.startsWith(QLatin1Char('[')) && line.endsWith(QLatin1Char(']'))) {
                    inMain = line == QLatin1String("[Desktop Entry]");
                    continue;
                }
                if (!inMain) {
                    continue;
                }
                const int equal = line.indexOf(QLatin1Char('='));
                if (equal <= 0) {
                    continue;
                }
                const QString key = line.left(equal).trimmed();
                const QString value = line.mid(equal + 1).trimmed();
                if (key == QLatin1String("Name")) {
                    name = value;
                } else if (key == QLatin1String("Exec")) {
                    exec = value;
                } else if (key == QLatin1String("Icon")) {
                    icon = value;
                } else if (key == QLatin1String("Type")) {
                    type = value;
                } else if (key == QLatin1String("NoDisplay")) {
                    visible = value.toLower() != QLatin1String("true");
                } else if (key == QLatin1String("Hidden")) {
                    hidden = value.toLower() == QLatin1String("true");
                }
            }
            if (!visible || hidden || name.isEmpty() || (!type.isEmpty() && type != QLatin1String("Application"))) {
                continue;
            }
            const QString id = desktopId(file, directory);
            if (id.isEmpty() || byId_.contains(id.toLower())) {
                continue;
            }
            const AppInfo app{id, name, icon};
            byId_.insert(id.toLower(), app);
            const QString program = programOf(exec).toLower();
            if (!program.isEmpty() && !genericPrograms().contains(program) && !byProgram_.contains(program)) {
                byProgram_.insert(program, app);
            }
        }
    }
}

std::optional<AppInfo> Catalog::fromUnit(const QString &unit) const
{
    const auto known = units_.constFind(unit);
    if (known != units_.constEnd()) {
        return known.value();
    }
    std::optional<AppInfo> app;
    static const QRegularExpression pattern(
        QStringLiteral("^app-(.+?)(?:@[^.]*\\.service|-\\d+\\.(?:scope|service))$"));
    const QRegularExpressionMatch match = pattern.match(unescapeUnit(unit));
    if (match.hasMatch()) {
        const QString stem = match.captured(1).toLower();
        const auto direct = byId_.constFind(stem);
        if (direct != byId_.constEnd()) {
            app = direct.value();
        } else {
            for (auto it = byId_.constBegin(); it != byId_.constEnd(); ++it) {
                if (stem.endsWith(QString(QLatin1Char('-')) + it.key())) {
                    app = it.value();
                    break;
                }
            }
        }
    }
    units_.insert(unit, app);
    return app;
}

std::optional<AppInfo> Catalog::fromProcess(const Process &process) const
{
    QString command;
    if (!process.command.isEmpty()) {
        command = process.command.split(QLatin1Char(' '), Qt::SkipEmptyParts).value(0);
    }
    for (const QString &program : {QFileInfo(command).fileName(), process.executable, process.name}) {
        const auto app = byProgram_.constFind(program.toLower());
        if (app != byProgram_.constEnd()) {
            return app.value();
        }
    }
    return std::nullopt;
}

QHash<QString, QPair<AppInfo, QVector<Process>>> groupApps(const QVector<Process> &processes,
                                                           const QString &user, const Catalog &catalog)
{
    QHash<int, Process> byPid;
    for (const Process &process : processes) {
        byPid.insert(process.pid, process);
    }

    auto startedByUser = [&byPid, &user](const Process &process) {
        QSet<QPair<int, qint64>> seen;
        const Process *current = &process;
        while (current != nullptr && !seen.contains(current->key)) {
            if (current->user == user) {
                return true;
            }
            seen.insert(current->key);
            const auto parent = byPid.constFind(current->parent);
            current = parent == byPid.constEnd() ? nullptr : &parent.value();
        }
        return false;
    };

    QHash<QPair<int, qint64>, std::optional<AppInfo>> known;
    std::function<std::optional<AppInfo>(const Process &)> appOf;
    appOf = [&](const Process &process) -> std::optional<AppInfo> {
        const auto cached = known.constFind(process.key);
        if (cached != known.constEnd()) {
            return cached.value();
        }
        known.insert(process.key, std::nullopt);
        if (process.user != user && !startedByUser(process)) {
            return std::nullopt;
        }
        std::optional<AppInfo> app;
        if (!process.unit.isEmpty()) {
            app = catalog.fromUnit(process.unit);
        }
        if (process.user == user && !app) {
            app = catalog.fromProcess(process);
        }
        if (!app) {
            const auto parent = byPid.constFind(process.parent);
            if (parent != byPid.constEnd() && parent->pid != process.pid) {
                app = appOf(parent.value());
            }
        }
        known[process.key] = app;
        return app;
    };

    QHash<QString, QPair<AppInfo, QVector<Process>>> groups;
    for (const Process &process : processes) {
        const auto app = appOf(process);
        if (app) {
            auto &group = groups[app->id];
            group.first = *app;
            group.second.append(process);
        }
    }
    return groups;
}

AppsPage::AppsPage(sl::Settings *settings, ProcessScanner *scanner, Catalog *catalog, QWidget *parent)
    : QWidget(parent)
    , settings_(settings)
    , scanner_(scanner)
    , catalog_(catalog)
{
    user_ = username(getuid());
    genericIcon_ = QIcon::fromTheme(QStringLiteral("application-x-executable"),
                                    style()->standardIcon(QStyle::SP_FileIcon));

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(0);

    view_ = new QTreeView;
    view_->setRootIsDecorated(false);
    view_->setSelectionMode(QAbstractItemView::SingleSelection);
    view_->setSelectionBehavior(QAbstractItemView::SelectRows);
    view_->setSortingEnabled(true);
    view_->setUniformRowHeights(true);
    view_->setTextElideMode(Qt::ElideRight);
    view_->header()->setStretchLastSection(false);
    view_->header()->setSectionsMovable(true);
    view_->header()->setContextMenuPolicy(Qt::CustomContextMenu);

    proxy_ = new AppsFilterProxy(this);
    proxy_->setSortRole(SortRole);
    proxy_->setDynamicSortFilter(true);

    model_ = new QStandardItemModel(this);
    {
        QStringList headers;
        for (const AppColumn &column : appColumns()) {
            headers.append(column.title);
        }
        model_->setHorizontalHeaderLabels(headers);
    }
    proxy_->setSourceModel(model_);
    view_->setModel(proxy_);

    QHeaderView *header = view_->header();
    for (int index = 0; index < appColumns().size(); ++index) {
        header->setSectionResizeMode(index, QHeaderView::Interactive);
        header->resizeSection(index, 90);
    }
    header->setSectionResizeMode(0, QHeaderView::Stretch);
    header->setMinimumSectionSize(50);

    layout->addWidget(view_, 1);

    auto *bar = new QWidget;
    auto *barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(0, 10, 0, 0);
    barLayout->setSpacing(10);
    search_ = new QLineEdit;
    search_->setPlaceholderText(sl::translate("Search"));
    search_->setClearButtonEnabled(true);
    search_->setMaximumWidth(280);
    barLayout->addWidget(search_, 1);
    barLayout->addStretch(1);

    endButton_ = new QPushButton(sl::translate("End Application"));
    endButton_->setEnabled(false);
    moreButton_ = new QToolButton;
    moreButton_->setEnabled(false);
    moreButton_->setPopupMode(QToolButton::InstantPopup);
    const QIcon moreIcon = QIcon::fromTheme(QStringLiteral("go-down"));
    if (moreIcon.isNull()) {
        moreButton_->setArrowType(Qt::DownArrow);
    } else {
        moreButton_->setIcon(moreIcon);
    }
    auto *menu = new QMenu(moreButton_);
    menu->setStyleSheet(sl::popupMenuStyleSheet());
    const auto specs = appActionSpecs();
    for (const QString &action : {QStringLiteral("kill"), QStringLiteral("stop"), QStringLiteral("continue")}) {
        QAction *item = menu->addAction(specs.value(action).label);
        if (action == QStringLiteral("stop")) {
            item->setToolTip(sl::translate("Pauses the application"));
        }
        connect(item, &QAction::triggered, this, [this, action] { signalSelected(action); });
        moreActions_.insert(action, item);
        if (action == QStringLiteral("kill")) {
            menu->addSeparator();
        }
    }
    moreButton_->setMenu(menu);
    barLayout->addWidget(sl::linkedButtons(endButton_, moreButton_), 0);
    layout->addWidget(bar, 0);

    restoreColumns();
    applySortFromSettings();
    view_->header()->setSortIndicatorShown(true);

    connect(view_->header(), &QHeaderView::customContextMenuRequested, this, &AppsPage::buildColumnMenu);
    connect(view_->header(), &QHeaderView::sortIndicatorChanged, this, [this](int logical, Qt::SortOrder order) {
        if (restoring_) {
            return;
        }
        const auto columns = appColumns();
        if (logical >= 0 && logical < columns.size()) {
            settings_->setString(QStringLiteral("Apps"), QStringLiteral("sort-column"), columns.at(logical).key);
            settings_->setBoolean(QStringLiteral("Apps"), QStringLiteral("sort-order-ascending"),
                                  order == Qt::AscendingOrder);
        }
    });
    connect(search_, &QLineEdit::textChanged, this, [this](const QString &text) {
        searchText_ = text.trimmed().toCaseFolded();
        static_cast<AppsFilterProxy *>(proxy_)->search = searchText_;
        static_cast<AppsFilterProxy *>(proxy_)->refilter();
    });
    connect(endButton_, &QPushButton::clicked, this, [this] { signalSelected(QStringLiteral("end")); });
    connect(view_->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            [this] { updateActions(); });

    refresh();
}

void AppsPage::restoreColumns()
{
    const auto columns = appColumns();
    QStringList shown = settings_->stringList(QStringLiteral("Apps"), QStringLiteral("visible-columns"),
                                              {QStringLiteral("name"), QStringLiteral("processes"),
                                               QStringLiteral("cpu"), QStringLiteral("memory")});
    if (!shown.contains(QStringLiteral("name"))) {
        shown.prepend(QStringLiteral("name"));
    }
    for (int index = 0; index < columns.size(); ++index) {
        view_->setColumnHidden(index, !shown.contains(columns.at(index).key));
    }
    restoring_ = true;
    int target = 0;
    for (const QString &key : shown) {
        for (int index = 0; index < columns.size(); ++index) {
            if (columns.at(index).key == key) {
                const int visual = view_->header()->visualIndex(index);
                if (visual >= 0) {
                    view_->header()->moveSection(visual, target);
                }
                ++target;
                break;
            }
        }
    }
    restoring_ = false;
}

void AppsPage::saveColumns()
{
    QStringList shown;
    const auto columns = appColumns();
    for (int visual = 0; visual < view_->header()->count(); ++visual) {
        const int logical = view_->header()->logicalIndex(visual);
        if (logical >= 0 && logical < columns.size() && !view_->isColumnHidden(logical)) {
            shown.append(columns.at(logical).key);
        }
    }
    settings_->setStringList(QStringLiteral("Apps"), QStringLiteral("visible-columns"), shown);
}

void AppsPage::useDefaultColumns()
{
    const auto columns = appColumns();
    restoring_ = true;
    for (int index = 0; index < columns.size(); ++index) {
        view_->setColumnHidden(index, !columns.at(index).shown);
        const int visual = view_->header()->visualIndex(index);
        if (visual >= 0) {
            view_->header()->moveSection(visual, index);
        }
    }
    restoring_ = false;
    saveColumns();
    refresh();
}

void AppsPage::buildColumnMenu(const QPoint &position)
{
    auto *menu = new QMenu(this);
    const auto columns = appColumns();
    const QStringList groupEnds = {QStringLiteral("started"), QStringLiteral("cpu-time"),
                                   QStringLiteral("swap"), QStringLiteral("disk-write-total")};
    for (int index = 0; index < columns.size(); ++index) {
        const AppColumn &column = columns.at(index);
        QAction *item = menu->addAction(column.title);
        item->setCheckable(true);
        item->setChecked(!view_->isColumnHidden(index));
        item->setEnabled(column.key != QStringLiteral("name"));
        connect(item, &QAction::toggled, this, [this, index](bool checked) {
            view_->setColumnHidden(index, !checked);
            if (checked) {
                const int visual = view_->header()->visualIndex(index);
                if (visual >= 0) {
                    view_->header()->moveSection(visual, view_->header()->count() - 1);
                }
            }
            saveColumns();
            refresh();
        });
        if (groupEnds.contains(column.key)) {
            menu->addSeparator();
        }
    }
    menu->addSeparator();
    QAction *defaults = menu->addAction(sl::translate("Use Default"));
    connect(defaults, &QAction::triggered, this, &AppsPage::useDefaultColumns);
    menu->exec(view_->header()->viewport()->mapToGlobal(position));
    delete menu;
}

void AppsPage::applySortFromSettings()
{
    const auto columns = appColumns();
    QString key = settings_->string(QStringLiteral("Apps"), QStringLiteral("sort-column"),
                                    QStringLiteral("memory"));
    int index = -1;
    for (int i = 0; i < columns.size(); ++i) {
        if (columns.at(i).key == key) {
            index = i;
            break;
        }
    }
    if (index < 0) {
        for (int i = 0; i < columns.size(); ++i) {
            if (columns.at(i).key == QStringLiteral("memory")) {
                index = i;
                break;
            }
        }
    }
    const bool ascending = settings_->boolean(QStringLiteral("Apps"), QStringLiteral("sort-order-ascending"), false);
    restoring_ = true;
    proxy_->sort(index, ascending ? Qt::AscendingOrder : Qt::DescendingOrder);
    view_->header()->setSortIndicator(index, ascending ? Qt::AscendingOrder : Qt::DescendingOrder);
    restoring_ = false;
}

ScanFeatures AppsPage::features() const
{
    ScanFeatures wanted;
    wanted.unit = true;
    wanted.command = true;
    const auto columns = appColumns();
    auto visible = [this, &columns](const QString &key) {
        for (int index = 0; index < columns.size(); ++index) {
            if (columns.at(index).key == key) {
                return !view_->isColumnHidden(index);
            }
        }
        return false;
    };
    if (visible(QStringLiteral("swap"))) {
        wanted.swap = true;
    }
    for (const QString &key : {QStringLiteral("disk-read"), QStringLiteral("disk-write"),
                               QStringLiteral("disk-read-total"), QStringLiteral("disk-write-total")}) {
        if (visible(key)) {
            wanted.io = true;
            break;
        }
    }
    for (const QString &key : {QStringLiteral("gpu"), QStringLiteral("video-memory"),
                               QStringLiteral("video-encoder"), QStringLiteral("video-decoder")}) {
        if (visible(key)) {
            wanted.gpu = true;
            break;
        }
    }
    return wanted;
}

void AppsPage::refresh()
{
    scanner_->request(features(), [this](const QVector<Process> &processes) {
        QVector<AppRow> rows;
        const auto groups = groupApps(processes, user_, *catalog_);
        members_.clear();
        for (auto it = groups.constBegin(); it != groups.constEnd(); ++it) {
            const AppInfo &app = it.value().first;
            const QVector<Process> &processesOfApp = it.value().second;
            AppRow row;
            row.id = app.id;
            row.name = app.name;
            row.icon = app.icon;
            row.processes = processesOfApp.size();
            double gpuTotal = -1;
            double encoderTotal = -1;
            double decoderTotal = -1;
            double readTotal = -1;
            double writeTotal = -1;
            for (const Process &process : processesOfApp) {
                row.cpu += process.cpu;
                row.cpuTime += process.cpuTime;
                row.memory += process.memory;
                row.swap += process.swap;
                if (process.gpu >= 0) {
                    gpuTotal = std::max(0.0, gpuTotal) + process.gpu;
                }
                if (process.diskRead >= 0) {
                    readTotal = std::max(0.0, readTotal) + process.diskRead;
                }
                if (process.diskWrite >= 0) {
                    writeTotal = std::max(0.0, writeTotal) + process.diskWrite;
                }
                row.started = row.started == 0 ? process.started : std::min(row.started, process.started);
                if (process.state == QLatin1String("T") || process.state == QLatin1String("t")) {
                    ++row.stopped;
                }
                if (process.diskReadTotal >= 0) {
                    row.diskReadTotal = std::max<qint64>(0, row.diskReadTotal) + process.diskReadTotal;
                }
                if (process.diskWriteTotal >= 0) {
                    row.diskWriteTotal = std::max<qint64>(0, row.diskWriteTotal) + process.diskWriteTotal;
                }
                if (process.videoMemory >= 0) {
                    row.videoMemory = std::max<qint64>(0, row.videoMemory) + process.videoMemory;
                }
                if (process.videoEncoder >= 0) {
                    encoderTotal = std::max(0.0, encoderTotal) + process.videoEncoder;
                }
                if (process.videoDecoder >= 0) {
                    decoderTotal = std::max(0.0, decoderTotal) + process.videoDecoder;
                }
                members_[app.id].append(qMakePair(process.pid, process.start));
            }
            row.gpu = gpuTotal < 0 ? -1 : std::min(100.0, gpuTotal);
            row.diskRead = readTotal < 0 ? -1 : readTotal;
            row.diskWrite = writeTotal < 0 ? -1 : writeTotal;
            row.videoEncoder = encoderTotal < 0 ? -1 : std::min(100.0, encoderTotal);
            row.videoDecoder = decoderTotal < 0 ? -1 : std::min(100.0, decoderTotal);
            rows.append(row);
        }
        rebuild(rows);
    });
}

void AppsPage::rebuild(const QVector<AppRow> &rows)
{
    lastRows_ = rows;
    QString selectedId;
    const QModelIndex current = view_->selectionModel()->currentIndex();
    if (current.isValid()) {
        selectedId = current.siblingAtColumn(0).data(IdRole).toString();
    }

    QSet<QString> existing;
    for (const AppRow &row : rows) {
        existing.insert(row.id);
    }
    QSet<QString> surviving;
    for (const QString &id : signaled_) {
        if (existing.contains(id)) {
            surviving.insert(id);
        }
    }
    signaled_ = surviving;

    const auto columns = appColumns();
    const QPalette palette = this->palette();
    const QColor disabled = palette.color(QPalette::Disabled, QPalette::Text);

    auto *model = new QStandardItemModel(this);
    QStringList headers;
    for (const AppColumn &column : columns) {
        headers.append(column.title);
    }
    model->setHorizontalHeaderLabels(headers);

    for (const AppRow &row : rows) {
        const bool paused = row.processes > 0 && row.stopped == row.processes;
        const bool signaled = signaled_.contains(row.id);
        const bool active = !paused && !signaled;
        QList<QStandardItem *> items;
        for (const AppColumn &column : columns) {
            const QVariant raw = appRawValue(column.key, row);
            QVariant text = formatValue(column.kind, raw);
            auto *item = new QStandardItem;
            item->setData(text, Qt::DisplayRole);
            if (column.kind == QLatin1String("text")) {
                item->setData(raw.toString(), SortRole);
                item->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
            } else {
                item->setData(raw.toDouble(), SortRole);
                item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            }
            QFont font = item->font();
            font.setItalic(paused);
            font.setStrikeOut(signaled);
            item->setFont(font);
            if (!active) {
                item->setForeground(disabled);
            }
            if (column.key == QStringLiteral("name")) {
                QIcon icon = QIcon::fromTheme(row.icon);
                if (icon.isNull()) {
                    icon = genericIcon_;
                }
                item->setIcon(icon);
                item->setData(row.id, IdRole);
                item->setData(paused, PausedRole);
                item->setData(row.processes, CountRole);
                item->setData(row.stopped, StoppedRole);
            }
            items.append(item);
        }
        model->appendRow(items);
    }

    QStandardItemModel *old = model_;
    model_ = model;
    proxy_->setSourceModel(model_);
    if (old != nullptr) {
        old->deleteLater();
    }

    static_cast<AppsFilterProxy *>(proxy_)->search = searchText_;
    static_cast<AppsFilterProxy *>(proxy_)->refilter();

    if (!selectedId.isEmpty()) {
        const QModelIndex source = findRow(selectedId);
        if (source.isValid()) {
            const QModelIndex mapped = proxy_->mapFromSource(source);
            if (mapped.isValid()) {
                view_->setCurrentIndex(mapped);
                view_->scrollTo(mapped);
            }
        }
    }
    updateActions();
}

QModelIndex AppsPage::findRow(const QString &id) const
{
    if (model_ == nullptr) {
        return {};
    }
    const QModelIndexList matches =
        model_->match(model_->index(0, 0), IdRole, id, 1, Qt::MatchExactly | Qt::MatchWrap);
    return matches.isEmpty() ? QModelIndex() : matches.first();
}

void AppsPage::updateActions()
{
    QModelIndex index = view_->selectionModel()->currentIndex();
    if (index.isValid()) {
        index = index.siblingAtColumn(0);
    }
    const bool selected = index.isValid();
    endButton_->setEnabled(selected);
    moreButton_->setEnabled(selected);
    if (!selected) {
        return;
    }
    const int stopped = index.data(StoppedRole).toInt();
    const int count = index.data(CountRole).toInt();
    for (auto it = moreActions_.begin(); it != moreActions_.end(); ++it) {
        if (it.key() == QStringLiteral("continue")) {
            it.value()->setEnabled(stopped > 0);
        } else if (it.key() == QStringLiteral("stop")) {
            it.value()->setEnabled(stopped < count);
        } else {
            it.value()->setEnabled(true);
        }
    }
}

void AppsPage::signalSelected(const QString &action)
{
    QModelIndex index = view_->selectionModel()->currentIndex();
    if (!index.isValid()) {
        return;
    }
    index = index.siblingAtColumn(0);
    const QString key = index.data(IdRole).toString();
    const QString name = index.data(Qt::DisplayRole).toString();
    const AppActionSpec spec = appActionSpecs().value(action);
    const QVector<QPair<int, qint64>> members = members_.value(key);
    if (spec.question.isEmpty()) {
        sendSignal(action, members, key);
        return;
    }
    const QString text = spec.question.arg(name) + QLatin1String("\n\n") + spec.warning;
    if (sl::askYesNo(this, text, spec.label, spec.button, sl::translate("Cancel"), true)) {
        sendSignal(action, members, key);
    }
}

void AppsPage::sendSignal(const QString &action, const QVector<QPair<int, qint64>> &members, const QString &key)
{
    const AppActionSpec spec = appActionSpecs().value(action);
    bool sent = false;
    QString failure;
    for (const auto &member : members) {
        const int descriptor = static_cast<int>(syscall(SYS_pidfd_open, member.first, 0));
        if (descriptor < 0) {
            if (failure.isEmpty()) {
                failure = QString::fromLocal8Bit(strerror(errno));
            }
            continue;
        }
        const auto stat = processStat(member.first);
        if (stat && stat->startTime == member.second) {
            if (syscall(SYS_pidfd_send_signal, descriptor, spec.signal, nullptr, 0) == 0) {
                sent = true;
            } else if (failure.isEmpty()) {
                failure = QString::fromLocal8Bit(strerror(errno));
            }
        }
        ::close(descriptor);
    }
    if (sent && (action == QStringLiteral("end") || action == QStringLiteral("kill"))) {
        signaled_.insert(key);
    }
    if (!failure.isEmpty()) {
        sl::showError(this, failure, spec.error);
    }
    refresh();
}
