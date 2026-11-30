#include "pages/processespage.h"

#include "format.h"
#include "proc.h"

#include <QAction>
#include <QCheckBox>
#include <QComboBox>
#include <QCoreApplication>
#include <QFileIconProvider>
#include <QFileInfo>
#include <QFileInfo>
#include <QFont>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QItemSelectionModel>
#include <QLineEdit>
#include <QMenu>
#include <QPalette>
#include <QProcess>
#include <QPushButton>
#include <QScrollBar>
#include <QSet>
#include <QSortFilterProxyModel>
#include <QStandardItemModel>
#include <QStandardPaths>
#include <QStyle>
#include <QTimer>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

#include <sys/syscall.h>
#include <unistd.h>

#include <cerrno>
#include <cstring>
#include <signal.h>

namespace {

enum Roles {
    SortRole = Qt::UserRole + 1,
    PidRole,
    StartRole,
    StateRole,
    UserRole,
    CommandRole,
    CpuRole,
};

enum class ValueKind { Text, Number, Percent, Size, State, Priority, Duration, Time, Rate, Total, Gpu };

struct ColumnSpec {
    QString key;
    QString title;
    ValueKind kind;
    bool shown;
};

QVector<ColumnSpec> processColumns()
{
    return {
        {QStringLiteral("name"), sl::translate("Name"), ValueKind::Text, true},
        {QStringLiteral("pid"), sl::translate("PID"), ValueKind::Number, true},
        {QStringLiteral("user"), sl::translate("User"), ValueKind::Text, true},
        {QStringLiteral("state"), sl::translate("State"), ValueKind::State, false},
        {QStringLiteral("priority"), sl::translate("Priority"), ValueKind::Priority, false},
        {QStringLiteral("started"), sl::translate("Started"), ValueKind::Time, false},
        {QStringLiteral("unit"), sl::translate("Systemd Unit"), ValueKind::Text, false},
        {QStringLiteral("command"), sl::translate("Command Line"), ValueKind::Text, false},
        {QStringLiteral("cpu"), sl::translate("CPU"), ValueKind::Percent, true},
        {QStringLiteral("cpu-time"), sl::translate("CPU Time"), ValueKind::Duration, false},
        {QStringLiteral("memory"), sl::translate("Memory"), ValueKind::Size, true},
        {QStringLiteral("virtual"), sl::translate("Virtual Memory"), ValueKind::Size, false},
        {QStringLiteral("resident"), sl::translate("Resident Memory"), ValueKind::Size, false},
        {QStringLiteral("shared"), sl::translate("Shared Memory"), ValueKind::Size, false},
        {QStringLiteral("swap"), sl::translate("Swap"), ValueKind::Total, false},
        {QStringLiteral("disk-read"), sl::translate("Disk Read"), ValueKind::Rate, false},
        {QStringLiteral("disk-write"), sl::translate("Disk Write"), ValueKind::Rate, false},
        {QStringLiteral("disk-read-total"), sl::translate("Disk Read Total"), ValueKind::Total, false},
        {QStringLiteral("disk-write-total"), sl::translate("Disk Write Total"), ValueKind::Total, false},
        {QStringLiteral("gpu"), sl::translate("GPU"), ValueKind::Gpu, false},
        {QStringLiteral("video-memory"), sl::translate("Video Memory"), ValueKind::Total, false},
        {QStringLiteral("video-encoder"), sl::translate("Video Encoder"), ValueKind::Gpu, false},
        {QStringLiteral("video-decoder"), sl::translate("Video Decoder"), ValueKind::Gpu, false},
    };
}

QString kindName(ValueKind kind)
{
    switch (kind) {
    case ValueKind::Text:
        return QStringLiteral("text");
    case ValueKind::Number:
        return QStringLiteral("number");
    case ValueKind::Percent:
        return QStringLiteral("percent");
    case ValueKind::Size:
        return QStringLiteral("size");
    case ValueKind::State:
        return QStringLiteral("state");
    case ValueKind::Priority:
        return QStringLiteral("priority");
    case ValueKind::Duration:
        return QStringLiteral("duration");
    case ValueKind::Time:
        return QStringLiteral("time");
    case ValueKind::Rate:
        return QStringLiteral("rate");
    case ValueKind::Total:
        return QStringLiteral("total");
    case ValueKind::Gpu:
        return QStringLiteral("gpu");
    }
    return QStringLiteral("text");
}

bool isNumeric(ValueKind kind)
{
    return kind != ValueKind::Text && kind != ValueKind::State;
}

QVariant rawValue(const QString &key, const Process &process)
{
    if (key == QLatin1String("name")) {
        return process.name;
    }
    if (key == QLatin1String("pid")) {
        return process.pid;
    }
    if (key == QLatin1String("user")) {
        return process.user;
    }
    if (key == QLatin1String("state")) {
        return process.state;
    }
    if (key == QLatin1String("priority")) {
        return process.nice;
    }
    if (key == QLatin1String("started")) {
        return process.started;
    }
    if (key == QLatin1String("unit")) {
        return process.unit;
    }
    if (key == QLatin1String("command")) {
        return process.command;
    }
    if (key == QLatin1String("cpu")) {
        return process.cpu;
    }
    if (key == QLatin1String("cpu-time")) {
        return process.cpuTime;
    }
    if (key == QLatin1String("memory")) {
        return process.memory;
    }
    if (key == QLatin1String("virtual")) {
        return process.virtualBytes;
    }
    if (key == QLatin1String("resident")) {
        return process.resident;
    }
    if (key == QLatin1String("shared")) {
        return process.shared;
    }
    if (key == QLatin1String("swap")) {
        return process.swap;
    }
    if (key == QLatin1String("disk-read")) {
        return process.diskRead;
    }
    if (key == QLatin1String("disk-write")) {
        return process.diskWrite;
    }
    if (key == QLatin1String("disk-read-total")) {
        return process.diskReadTotal;
    }
    if (key == QLatin1String("disk-write-total")) {
        return process.diskWriteTotal;
    }
    if (key == QLatin1String("gpu")) {
        return process.gpu;
    }
    if (key == QLatin1String("video-memory")) {
        return process.videoMemory;
    }
    if (key == QLatin1String("video-encoder")) {
        return process.videoEncoder;
    }
    if (key == QLatin1String("video-decoder")) {
        return process.videoDecoder;
    }
    return {};
}

struct ActionSpec {
    int signal = 0;
    QString label;
    QString question;
    QString warning;
    QString button;
    QString error;
};

QHash<QString, ActionSpec> actionSpecs()
{
    return {
        {QStringLiteral("end"),
         {SIGTERM, sl::translate("End Process"), sl::translate("End \"%1\"?"),
          sl::translate("The process will be asked to quit. It may lose unsaved work."),
          sl::translate("End Process"), sl::translate("Could not end the process")}},
        {QStringLiteral("kill"),
         {SIGKILL, sl::translate("Kill Process"), sl::translate("Kill \"%1\"?"),
          sl::translate("The process will stop immediately. Unsaved work may be lost."),
          sl::translate("Kill Process"), sl::translate("Could not kill the process")}},
        {QStringLiteral("stop"),
         {SIGSTOP, sl::translate("Stop Process"), QString(), QString(), QString(),
          sl::translate("Could not stop the process")}},
        {QStringLiteral("continue"),
         {SIGCONT, sl::translate("Continue Process"), QString(), QString(), QString(),
          sl::translate("Could not continue the process")}},
    };
}

class ProcessFilterProxy : public QSortFilterProxyModel
{
public:
    using QSortFilterProxyModel::QSortFilterProxyModel;

    void refilter() { invalidateFilter(); }

    bool tree = false;
    QString mode = QStringLiteral("all");
    QString user;
    QString search;

protected:
    bool filterAcceptsRow(int row, const QModelIndex &parent) const override
    {
        const QModelIndex index = sourceModel()->index(row, 0, parent);
        if (rowMatches(index)) {
            return true;
        }
        if (!tree) {
            return false;
        }
        const int children = sourceModel()->rowCount(index);
        for (int child = 0; child < children; ++child) {
            if (filterAcceptsRow(child, index)) {
                return true;
            }
        }
        return false;
    }

private:
    bool rowMatches(const QModelIndex &index) const
    {
        if (mode == QLatin1String("mine") && index.data(UserRole).toString() != user) {
            return false;
        }
        if (mode == QLatin1String("active")) {
            const double cpu = index.data(CpuRole).toDouble();
            if (!(cpu > 0) && index.data(StateRole).toString() != QLatin1String("R")) {
                return false;
            }
        }
        if (search.isEmpty()) {
            return true;
        }
        const QString name = index.data(Qt::DisplayRole).toString().toCaseFolded();
        const QString userValue = index.data(UserRole).toString().toCaseFolded();
        const QString pid = QString::number(index.data(PidRole).toInt());
        const QString command = index.data(CommandRole).toString().toCaseFolded();
        return name.contains(search) || userValue.contains(search) || pid.contains(search)
            || command.contains(search);
    }
};

} // namespace

ProcessesPage::ProcessesPage(sl::Settings *settings, ProcessScanner *scanner, QWidget *parent)
    : QWidget(parent)
    , settings_(settings)
    , scanner_(scanner)
{
    user_ = username(getuid());
    genericIcon_ = QIcon::fromTheme(QStringLiteral("application-x-executable"),
                                    style()->standardIcon(QStyle::SP_FileIcon));

    showTree_ = settings_->boolean(QStringLiteral("Processes"), QStringLiteral("tree"), false);
    viewFilter_ = settings_->string(QStringLiteral("Processes"), QStringLiteral("view"), QStringLiteral("all"));

    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(0);

    view_ = new QTreeView;
    view_->setRootIsDecorated(showTree_);
    view_->setAlternatingRowColors(false);
    view_->setSelectionMode(QAbstractItemView::SingleSelection);
    view_->setSelectionBehavior(QAbstractItemView::SelectRows);
    view_->setSortingEnabled(true);
    view_->setUniformRowHeights(true);
    view_->setTextElideMode(Qt::ElideRight);
    view_->header()->setStretchLastSection(false);
    view_->header()->setSectionsMovable(true);
    view_->header()->setContextMenuPolicy(Qt::CustomContextMenu);

    proxy_ = new ProcessFilterProxy(this);
    proxy_->setSortRole(SortRole);
    proxy_->setDynamicSortFilter(true);

    model_ = new QStandardItemModel(this);
    {
        QStringList headers;
        for (const ColumnSpec &column : processColumns()) {
            headers.append(column.title);
        }
        model_->setHorizontalHeaderLabels(headers);
    }
    proxy_->setSourceModel(model_);
    view_->setModel(proxy_);

    QHeaderView *header = view_->header();
    for (int index = 0; index < processColumns().size(); ++index) {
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

    viewMode_ = new QComboBox;
    viewMode_->addItem(sl::translate("All Processes"), QStringLiteral("all"));
    viewMode_->addItem(sl::translate("My Processes"), QStringLiteral("mine"));
    viewMode_->addItem(sl::translate("Active Processes"), QStringLiteral("active"));
    const int modeIndex = viewMode_->findData(viewFilter_);
    viewMode_->setCurrentIndex(modeIndex >= 0 ? modeIndex : 0);
    barLayout->addWidget(viewMode_, 0);

    treeCheck_ = new QCheckBox(sl::translate("Process tree"));
    treeCheck_->setToolTip(sl::translate("Show each process under the one that started it"));
    treeCheck_->setChecked(showTree_);
    barLayout->addWidget(treeCheck_, 0);

    barLayout->addStretch(1);

    endButton_ = new QPushButton(sl::translate("End Process"));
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
    const auto specs = actionSpecs();
    for (const QString &action : {QStringLiteral("kill"), QStringLiteral("stop"), QStringLiteral("continue")}) {
        QAction *item = menu->addAction(specs.value(action).label);
        if (action == QStringLiteral("stop")) {
            item->setToolTip(sl::translate("Pauses the process"));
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

    connect(view_->header(), &QHeaderView::customContextMenuRequested, this, &ProcessesPage::buildColumnMenu);
    connect(view_->header(), &QHeaderView::sortIndicatorChanged, this, [this](int logical, Qt::SortOrder order) {
        if (restoring_) {
            return;
        }
        const auto columns = processColumns();
        if (logical >= 0 && logical < columns.size()) {
            settings_->setString(QStringLiteral("Processes"), QStringLiteral("sort-column"),
                                 columns.at(logical).key);
            settings_->setBoolean(QStringLiteral("Processes"), QStringLiteral("sort-order-ascending"),
                                  order == Qt::AscendingOrder);
        }
    });
    connect(search_, &QLineEdit::textChanged, this, [this](const QString &text) {
        searchText_ = text.trimmed().toCaseFolded();
        auto *filter = static_cast<ProcessFilterProxy *>(proxy_);
        filter->search = searchText_;
        filter->refilter();
        if (showTree_) {
            view_->expandAll();
        }
    });
    connect(viewMode_, QOverload<int>::of(&QComboBox::currentIndexChanged), this, [this](int index) {
        viewFilter_ = viewMode_->itemData(index).toString();
        settings_->setString(QStringLiteral("Processes"), QStringLiteral("view"), viewFilter_);
        auto *filter = static_cast<ProcessFilterProxy *>(proxy_);
        filter->mode = viewFilter_;
        filter->refilter();
        if (showTree_) {
            view_->expandAll();
        }
    });
    connect(treeCheck_, &QCheckBox::toggled, this, [this](bool checked) {
        showTree_ = checked;
        settings_->setBoolean(QStringLiteral("Processes"), QStringLiteral("tree"), showTree_);
        view_->setRootIsDecorated(showTree_);
        expandWhenFilled_ = showTree_;
        rebuild(lastProcesses_);
    });
    connect(view_, &QTreeView::expanded, this, [this](const QModelIndex &index) {
        if (showTree_ && !restoringTree_) {
            expandedRows_.insert({index.data(PidRole).toInt(), index.data(StartRole).toLongLong()});
        }
    });
    connect(view_, &QTreeView::collapsed, this, [this](const QModelIndex &index) {
        if (!restoringTree_) {
            expandedRows_.remove({index.data(PidRole).toInt(), index.data(StartRole).toLongLong()});
        }
    });
    connect(endButton_, &QPushButton::clicked, this, [this] { signalSelected(QStringLiteral("end")); });
    connect(view_->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            [this] { updateActions(); });

    auto *filter = static_cast<ProcessFilterProxy *>(proxy_);
    filter->tree = showTree_;
    filter->mode = viewFilter_;
    filter->user = user_;
    filter->search = searchText_;

    refresh();
}

void ProcessesPage::restoreColumns()
{
    const auto columns = processColumns();
    QStringList shown = settings_->stringList(QStringLiteral("Processes"), QStringLiteral("visible-columns"),
                                              {QStringLiteral("name"), QStringLiteral("pid"),
                                               QStringLiteral("user"), QStringLiteral("cpu"),
                                               QStringLiteral("memory")});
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

void ProcessesPage::saveColumns()
{
    QStringList shown;
    const auto columns = processColumns();
    for (int visual = 0; visual < view_->header()->count(); ++visual) {
        const int logical = view_->header()->logicalIndex(visual);
        if (logical >= 0 && logical < columns.size() && !view_->isColumnHidden(logical)) {
            shown.append(columns.at(logical).key);
        }
    }
    settings_->setStringList(QStringLiteral("Processes"), QStringLiteral("visible-columns"), shown);
}

void ProcessesPage::useDefaultColumns()
{
    const auto columns = processColumns();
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

void ProcessesPage::buildColumnMenu(const QPoint &position)
{
    auto *menu = new QMenu(this);
    const auto columns = processColumns();
    const QStringList groupEnds = {QStringLiteral("command"), QStringLiteral("cpu-time"),
                                   QStringLiteral("swap"), QStringLiteral("disk-write-total")};
    for (int index = 0; index < columns.size(); ++index) {
        const ColumnSpec &column = columns.at(index);
        QAction *item = menu->addAction(column.title);
        item->setCheckable(true);
        item->setChecked(!view_->isColumnHidden(index));
        item->setEnabled(column.key != QStringLiteral("name"));
        connect(item, &QAction::toggled, this, [this, index, column](bool checked) {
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
    connect(defaults, &QAction::triggered, this, &ProcessesPage::useDefaultColumns);
    menu->exec(view_->header()->viewport()->mapToGlobal(position));
    delete menu;
}

void ProcessesPage::applySortFromSettings()
{
    const auto columns = processColumns();
    QString key = settings_->string(QStringLiteral("Processes"), QStringLiteral("sort-column"),
                                    QStringLiteral("memory"));
    int index = -1;
    for (int i = 0; i < columns.size(); ++i) {
        if (columns.at(i).key == key) {
            index = i;
            break;
        }
    }
    if (index < 0) {
        key = QStringLiteral("memory");
        for (int i = 0; i < columns.size(); ++i) {
            if (columns.at(i).key == key) {
                index = i;
                break;
            }
        }
    }
    const bool ascending =
        settings_->boolean(QStringLiteral("Processes"), QStringLiteral("sort-order-ascending"), false);
    restoring_ = true;
    proxy_->sort(index, ascending ? Qt::AscendingOrder : Qt::DescendingOrder);
    view_->header()->setSortIndicator(index, ascending ? Qt::AscendingOrder : Qt::DescendingOrder);
    restoring_ = false;
}

ScanFeatures ProcessesPage::features() const
{
    ScanFeatures wanted;
    const QStringList keys = {QStringLiteral("name"), QStringLiteral("pid"), QStringLiteral("user"),
                              QStringLiteral("state"), QStringLiteral("priority"), QStringLiteral("started"),
                              QStringLiteral("unit"), QStringLiteral("command"), QStringLiteral("cpu"),
                              QStringLiteral("cpu-time"), QStringLiteral("memory"), QStringLiteral("virtual"),
                              QStringLiteral("resident"), QStringLiteral("shared"), QStringLiteral("swap"),
                              QStringLiteral("disk-read"), QStringLiteral("disk-write"),
                              QStringLiteral("disk-read-total"), QStringLiteral("disk-write-total"),
                              QStringLiteral("gpu"), QStringLiteral("video-memory"),
                              QStringLiteral("video-encoder"), QStringLiteral("video-decoder")};
    auto visible = [this, &keys](const QString &key) {
        const int index = keys.indexOf(key);
        return index >= 0 && !view_->isColumnHidden(index);
    };
    if (visible(QStringLiteral("command"))) {
        wanted.command = true;
    }
    if (visible(QStringLiteral("unit"))) {
        wanted.unit = true;
    }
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

void ProcessesPage::refresh()
{
    scanner_->request(features(), [this](const QVector<Process> &processes) { rebuild(processes); });
}

QIcon ProcessesPage::iconFor(const Process &process)
{
    const QString cacheKey = process.executable + QLatin1Char('|') + process.name;
    const auto known = icons_.constFind(cacheKey);
    if (known != icons_.constEnd()) {
        return known.value();
    }
    QIcon icon = QIcon::fromTheme(process.name);
    if (icon.isNull()) {
        icon = QIcon::fromTheme(process.executable);
    }
    if (icon.isNull()) {
        const QFileInfo info(process.executable);
        if (info.exists()) {
            QFileIconProvider provider;
            icon = provider.icon(info);
        }
    }
    if (icon.isNull()) {
        icon = genericIcon_;
    }
    icons_.insert(cacheKey, icon);
    return icon;
}

void ProcessesPage::rebuild(const QVector<Process> &processes)
{
    lastProcesses_ = processes;
    // The model is replaced below, which collapses every expanded row until the
    // deferred restore runs. Painting that intermediate state once per refresh
    // makes an expanded tree flash and the viewport appear to jump, so keep the
    // view frozen until the expansion and scroll position are restored.
    view_->setUpdatesEnabled(false);
    const QSet<QPair<int, qint64>> expandedRows = expandedRows_;
    const int verticalPosition = view_->verticalScrollBar()->value();
    const int horizontalPosition = view_->horizontalScrollBar()->value();
    // Anchor on the row at the top of the viewport. A pixel offset is not
    // stable across rebuilds: expanding a node inserts rows above the viewport,
    // so the same offset points at a different process every second.
    const QModelIndex topIndex = view_->indexAt(QPoint(0, 0));
    int topPid = -1;
    qint64 topStart = 0;
    if (topIndex.isValid()) {
        topPid = topIndex.data(PidRole).toInt();
        topStart = topIndex.data(StartRole).toLongLong();
    }

    int selectedPid = -1;
    qint64 selectedStart = 0;
    const QModelIndex current = view_->selectionModel()->currentIndex();
    if (current.isValid()) {
        selectedPid = current.data(PidRole).toInt();
        selectedStart = current.data(StartRole).toLongLong();
    }

    QHash<QPair<int, qint64>, QString> surviving;
    for (const Process &process : processes) {
        const auto it = signaled_.constFind(process.key);
        if (it != signaled_.constEnd()) {
            surviving.insert(process.key, it.value());
        }
    }
    signaled_ = surviving;

    const auto columns = processColumns();
    const QPalette palette = this->palette();
    const QColor disabled = palette.color(QPalette::Disabled, QPalette::Text);

    auto *model = new QStandardItemModel(this);
    QStringList headers;
    for (const ColumnSpec &column : columns) {
        headers.append(column.title);
    }
    model->setHorizontalHeaderLabels(headers);

    QHash<int, QList<QStandardItem *>> rows;
    QHash<int, QStandardItem *> nameItems;
    for (const Process &process : processes) {
        const bool paused = process.state == QLatin1String("T") || process.state == QLatin1String("t");
        const bool signaled = signaled_.contains(process.key);
        const bool active = !paused && !signaled;
        QList<QStandardItem *> items;
        for (const ColumnSpec &column : columns) {
            const QVariant raw = rawValue(column.key, process);
            QVariant text;
            if (column.kind == ValueKind::State) {
                text = formatValue(QStringLiteral("state"), raw);
            } else if (column.kind == ValueKind::Text) {
                text = raw;
            } else {
                text = formatValue(kindName(column.kind), raw);
            }
            auto *item = new QStandardItem;
            item->setData(text, Qt::DisplayRole);
            if (isNumeric(column.kind)) {
                item->setData(raw.toDouble(), SortRole);
                item->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
            } else {
                item->setData(raw.toString(), SortRole);
            }
            if (column.kind == ValueKind::Text || column.kind == ValueKind::Number) {
                item->setTextAlignment(Qt::AlignLeft | Qt::AlignVCenter);
            }
            QFont font = item->font();
            font.setItalic(paused);
            font.setStrikeOut(signaled);
            item->setFont(font);
            if (!active) {
                item->setForeground(disabled);
            }
            if (column.key == QStringLiteral("name")) {
                item->setIcon(iconFor(process));
                item->setToolTip(process.command.isEmpty() ? process.name : process.command);
                item->setData(process.pid, PidRole);
                item->setData(process.start, StartRole);
                item->setData(process.state, StateRole);
                item->setData(process.user, UserRole);
                item->setData(process.command, CommandRole);
                item->setData(process.cpu, CpuRole);
            }
            items.append(item);
        }
        rows.insert(process.pid, items);
        nameItems.insert(process.pid, items.first());
    }

    QSet<int> attached;
    if (showTree_) {
        for (const Process &process : processes) {
            const int parent = process.parent;
            if (parent > 0 && parent != process.pid && nameItems.contains(parent)) {
                nameItems.value(parent)->appendRow(rows.value(process.pid));
                attached.insert(process.pid);
            }
        }
    }
    for (const Process &process : processes) {
        if (!attached.contains(process.pid)) {
            model->appendRow(rows.value(process.pid));
        }
    }

    QStandardItemModel *old = model_;
    model_ = model;
    proxy_->setSourceModel(model_);
    if (old != nullptr) {
        old->deleteLater();
    }

    auto *filter = static_cast<ProcessFilterProxy *>(proxy_);
    filter->tree = showTree_;
    filter->mode = viewFilter_;
    filter->user = user_;
    filter->search = searchText_;
    filter->refilter();

    const bool expandAllNow = expandWhenFilled_ && showTree_ && !processes.isEmpty();
    if (expandAllNow) {
        expandWhenFilled_ = false;
        view_->expandAll();
    }

    if (selectedPid >= 0) {
        const QModelIndex source = findRow(selectedPid, selectedStart);
        if (source.isValid()) {
            const QModelIndex mapped = proxy_->mapFromSource(source);
            if (mapped.isValid()) {
                view_->setCurrentIndex(mapped);
            }
        }
    }
    // QTreeView finishes resetting and re-sorting after setSourceModel() returns.
    // Restore after that deferred layout work, or the viewport jumps to the
    // selected row (or to the top) on every scanner update. The expanded rows
    // must be restored too: they live in the replaced model.
    QTimer::singleShot(0, view_, [this, verticalPosition, horizontalPosition, expandedRows, topPid,
                                  topStart, restoreExpanded = showTree_ && !expandAllNow] {
        if (restoreExpanded) {
            restoringTree_ = true;
            for (const auto &key : expandedRows) {
                const QModelIndex source = findRow(key.first, key.second);
                if (!source.isValid()) {
                    continue;
                }
                const QModelIndex mapped = proxy_->mapFromSource(source);
                if (mapped.isValid()) {
                    view_->expand(mapped);
                }
            }
            restoringTree_ = false;
            expandedRows_ = expandedRows;
        }
        view_->horizontalScrollBar()->setValue(horizontalPosition);
        view_->verticalScrollBar()->setValue(verticalPosition);
        if (topPid >= 0) {
            const QModelIndex source = findRow(topPid, topStart);
            const QModelIndex mapped = source.isValid() ? proxy_->mapFromSource(source) : QModelIndex();
            if (mapped.isValid() && !view_->visualRect(mapped).isNull()) {
                view_->scrollTo(mapped, QAbstractItemView::PositionAtTop);
            }
        }
        view_->setUpdatesEnabled(true);
        view_->viewport()->update();
    });
    updateActions();
}

QModelIndex ProcessesPage::findRow(int pid, qint64 start) const
{
    if (model_ == nullptr) {
        return {};
    }
    const QModelIndexList matches =
        model_->match(model_->index(0, 0), PidRole, pid, 1, Qt::MatchRecursive | Qt::MatchWrap);
    for (const QModelIndex &index : matches) {
        if (index.data(StartRole).toLongLong() == start) {
            return index;
        }
    }
    return {};
}

void ProcessesPage::updateActions()
{
    const QModelIndex index = view_->selectionModel()->currentIndex();
    const bool selected = index.isValid();
    endButton_->setEnabled(selected);
    moreButton_->setEnabled(selected);
    if (!selected) {
        return;
    }
    const QString state = index.data(StateRole).toString();
    const bool stopped = state == QLatin1String("T") || state == QLatin1String("t");
    for (auto it = moreActions_.begin(); it != moreActions_.end(); ++it) {
        if (it.key() == QStringLiteral("continue")) {
            it.value()->setEnabled(stopped);
        } else if (it.key() == QStringLiteral("stop")) {
            it.value()->setEnabled(!stopped);
        } else {
            it.value()->setEnabled(true);
        }
    }
}

void ProcessesPage::signalSelected(const QString &action)
{
    const QModelIndex index = view_->selectionModel()->currentIndex();
    if (!index.isValid()) {
        return;
    }
    const QString name = index.data(Qt::DisplayRole).toString();
    const int pid = index.data(PidRole).toInt();
    const qint64 start = index.data(StartRole).toLongLong();
    const ActionSpec spec = actionSpecs().value(action);
    if (spec.question.isEmpty()) {
        sendSignal(action, pid, start);
        return;
    }
    const QString text = spec.question.arg(name) + QLatin1String("\n\n") + spec.warning;
    if (sl::askYesNo(this, text, spec.label, spec.button, sl::translate("Cancel"), true)) {
        sendSignal(action, pid, start);
    }
}

void ProcessesPage::sendSignal(const QString &action, int pid, qint64 start)
{
    const ActionSpec spec = actionSpecs().value(action);
    unsigned int owner = getuid();
    for (const Process &process : lastProcesses_) {
        if (process.pid == pid && process.start == start) {
            owner = process.uid;
            break;
        }
    }
    // Signalling another user's process needs root, so ask polkit for
    // permission and run the installed helper through pkexec. A process that
    // already runs as root can signal anything directly.
    if (owner != getuid() && geteuid() != 0) {
        sendPrivilegedSignal(action, pid, start);
        return;
    }
    const int descriptor = static_cast<int>(syscall(SYS_pidfd_open, pid, 0));
    if (descriptor < 0) {
        sl::showError(this, QString::fromLocal8Bit(strerror(errno)), spec.error);
        return;
    }
    const auto stat = processStat(pid);
    if (!stat || stat->startTime != start) {
        ::close(descriptor);
        sl::showError(this, sl::translate("The selected process has already exited."), spec.error);
        return;
    }
    if (syscall(SYS_pidfd_send_signal, descriptor, spec.signal, nullptr, 0) != 0) {
        sl::showError(this, QString::fromLocal8Bit(strerror(errno)), spec.error);
    } else if (action == QStringLiteral("end") || action == QStringLiteral("kill")) {
        signaled_.insert(qMakePair(pid, start), action);
    }
    ::close(descriptor);
    refresh();
}

void ProcessesPage::sendPrivilegedSignal(const QString &action, int pid, qint64 start)
{
    const ActionSpec spec = actionSpecs().value(action);
    QString helper = QCoreApplication::applicationDirPath() + QStringLiteral("/miryulight-kill");
    if (!QFileInfo::exists(helper)) {
        helper = QStringLiteral(MIRYULIGHT_KILL_HELPER);
    }
    const QString pkexec = QStandardPaths::findExecutable(QStringLiteral("pkexec"));
    if (pkexec.isEmpty() || !QFileInfo::exists(helper)) {
        sl::showError(this, sl::translate("Polkit authentication is not available on this system."),
                      spec.error);
        return;
    }

    auto *process = new QProcess(this);
    connect(process, QOverload<int, QProcess::ExitStatus>::of(&QProcess::finished), this,
            [this, process, action, pid, start, spec](int code, QProcess::ExitStatus status) {
                const QString message =
                    QString::fromLocal8Bit(process->readAllStandardError()).trimmed();
                process->deleteLater();
                if (status == QProcess::NormalExit && code == 0) {
                    if (action == QStringLiteral("end") || action == QStringLiteral("kill")) {
                        signaled_.insert(qMakePair(pid, start), action);
                    }
                    refresh();
                    return;
                }
                const bool authenticationRejected =
                    status == QProcess::NormalExit && (code == 126 || code == 127);
                if (authenticationRejected
                    && (action == QStringLiteral("end") || action == QStringLiteral("kill"))) {
                    const char *denial = action == QStringLiteral("kill")
                        ? "You do not have permission to forcibly end other users' processes. "
                          "Please authenticate with polkit again and try again."
                        : "You do not have permission to end other users' processes. "
                          "Please authenticate with polkit again and try again.";
                    sl::showError(this, sl::translate(denial), spec.error);
                } else {
                    sl::showError(this,
                                  message.isEmpty()
                                      ? sl::translate("The process could not be signalled.")
                                      : message,
                                  spec.error);
                }
                refresh();
            });
    connect(process, &QProcess::errorOccurred, this,
            [this, process, spec](QProcess::ProcessError error) {
                if (error == QProcess::FailedToStart) {
                    process->deleteLater();
                    sl::showError(this,
                                  sl::translate("Polkit authentication is not available on this system."),
                                  spec.error);
                }
            });
    process->start(pkexec, {helper, QStringLiteral("--signal"), QString::number(spec.signal),
                            QStringLiteral("--pid"), QString::number(pid), QStringLiteral("--start"),
                            QString::number(start)});
}
