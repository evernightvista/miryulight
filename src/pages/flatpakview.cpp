#include "pages/flatpakview.h"

#include "disk.h"
#include "format.h"
#include "pages/storagepage.h"
#include "platform.h"

#include <QDir>
#include <QFileInfo>
#include <QFont>
#include <QHBoxLayout>
#include <QHeaderView>
#include <QIcon>
#include <QItemSelectionModel>
#include <QLabel>
#include <QPalette>
#include <QProgressBar>
#include <QSortFilterProxyModel>
#include <QStandardItem>
#include <QStandardItemModel>
#include <QToolButton>
#include <QTreeView>
#include <QVBoxLayout>

#include <algorithm>

#ifdef MIRYULIGHT_HAVE_FLATPAK
// GLib's GDBusInterfaceInfo has a member named "signals", which Qt defines as a
// keyword. Hide Qt's keyword macros while the Flatpak headers are parsed.
#pragma push_macro("signals")
#pragma push_macro("slots")
#pragma push_macro("emit")
#undef signals
#undef slots
#undef emit
#include <flatpak.h>
#pragma pop_macro("emit")
#pragma pop_macro("slots")
#pragma pop_macro("signals")
#endif

namespace {

enum Roles {
    SortRole = Qt::UserRole + 1,
    KeyRole,
    SizeRole,
    RuntimeRole,
};

} // namespace

bool flatpakAvailable()
{
#ifdef MIRYULIGHT_HAVE_FLATPAK
    return true;
#else
    return false;
#endif
}

FlatpakView::FlatpakView(StoragePage *page, std::function<void()> leave)
    : ChunkView(page)
    , leave_(std::move(leave))
{
    auto *layout = new QVBoxLayout(this);
    layout->setContentsMargins(10, 10, 10, 10);
    layout->setSpacing(10);

    auto *header = new QWidget;
    auto *headerLayout = new QHBoxLayout(header);
    headerLayout->setContentsMargins(0, 0, 0, 0);
    headerLayout->setSpacing(10);
    auto *back = new QToolButton;
    back->setIcon(sl::themedIcon(QStringLiteral("go-previous"), QStyle::SP_ArrowLeft));
    back->setToolTip(sl::translate("Back to the overview"));
    back->setAutoRaise(true);
    headerLayout->addWidget(back, 0);
    auto *title = new QLabel(sl::translate("Flatpak"));
    QFont font = title->font();
    font.setBold(true);
    title->setFont(font);
    headerLayout->addWidget(title, 1);
    spinner_ = new QProgressBar;
    spinner_->setRange(0, 0);
    spinner_->setTextVisible(false);
    spinner_->setFixedSize(70, 6);
    spinner_->setVisible(false);
    headerLayout->addWidget(spinner_, 0);
    auto *refresh = new QToolButton;
    refresh->setIcon(sl::themedIcon(QStringLiteral("view-refresh"), QStyle::SP_BrowserReload));
    refresh->setToolTip(sl::translate("Measure again"));
    refresh->setAutoRaise(true);
    headerLayout->addWidget(refresh, 0);
    layout->addWidget(header, 0);

    model_ = new QStandardItemModel(this);
    model_->setHorizontalHeaderLabels(
        {sl::translate("Name"), sl::translate("Type"), sl::translate("Installation"), sl::translate("Size")});
    proxy_ = new QSortFilterProxyModel(this);
    proxy_->setSortRole(SortRole);
    proxy_->setDynamicSortFilter(true);
    proxy_->setSourceModel(model_);

    view_ = new QTreeView;
    view_->setModel(proxy_);
    view_->setRootIsDecorated(false);
    view_->setSortingEnabled(true);
    view_->setSelectionMode(QAbstractItemView::ExtendedSelection);
    view_->setSelectionBehavior(QAbstractItemView::SelectRows);
    view_->setTextElideMode(Qt::ElideRight);
    view_->setUniformRowHeights(true);
    view_->header()->setStretchLastSection(false);
    view_->header()->setSectionResizeMode(0, QHeaderView::Stretch);
    view_->header()->setSectionResizeMode(1, QHeaderView::Interactive);
    view_->header()->setSectionResizeMode(2, QHeaderView::Interactive);
    view_->header()->setSectionResizeMode(3, QHeaderView::Interactive);
    view_->header()->resizeSection(1, 90);
    view_->header()->resizeSection(2, 100);
    view_->header()->resizeSection(3, 90);
    view_->sortByColumn(3, Qt::DescendingOrder);
    layout->addWidget(view_, 1);

    auto *bar = new QWidget;
    auto *barLayout = new QHBoxLayout(bar);
    barLayout->setContentsMargins(0, 0, 0, 0);
    summary_ = new QLabel;
    summary_->setStyleSheet(QStringLiteral("color: palette(mid);"));
    barLayout->addWidget(summary_, 1);
    layout->addWidget(bar, 0);

    connect(back, &QToolButton::clicked, this, &FlatpakView::goBack);
    connect(refresh, &QToolButton::clicked, this, &FlatpakView::load);
    connect(view_->selectionModel(), &QItemSelectionModel::selectionChanged, this,
            [this] { updateSummary(); });
}

void FlatpakView::goBack()
{
    stop();
    if (leave_) {
        leave_();
    }
}

QStringList FlatpakView::selectedKeys() const
{
    QStringList keys;
    const QModelIndexList rows = view_->selectionModel()->selectedRows(0);
    for (const QModelIndex &index : rows) {
        keys.append(index.data(KeyRole).toString());
    }
    return keys;
}

void FlatpakView::load()
{
    if (measurer_ != nullptr) {
        measurer_->stop();
        measurer_->deleteLater();
        measurer_ = nullptr;
    }
    const QStringList selected = selectedKeys();
    refs_.clear();
    sizes_.clear();
    data_.clear();
    owners_.clear();
    pending_.clear();
    rowItems_.clear();

#ifdef MIRYULIGHT_HAVE_FLATPAK
    QHash<QString, qint64> extensions;
    GError *error = nullptr;
    FlatpakInstallation *user = flatpak_installation_new_user(nullptr, &error);
    if (error != nullptr) {
        g_error_free(error);
        error = nullptr;
    }
    GPtrArray *systems = flatpak_get_system_installations(nullptr, &error);
    if (error != nullptr) {
        g_error_free(error);
        error = nullptr;
    }
    QVector<FlatpakInstallation *> installations;
    if (user != nullptr) {
        installations.append(user);
    }
    if (systems != nullptr) {
        for (guint index = 0; index < systems->len; ++index) {
            installations.append(static_cast<FlatpakInstallation *>(g_ptr_array_index(systems, index)));
        }
    }

    for (FlatpakInstallation *installation : installations) {
        const QString installationId = QString::fromUtf8(flatpak_installation_get_id(installation));
        const bool isUser = flatpak_installation_get_is_user(installation) != FALSE;
        GPtrArray *installed = flatpak_installation_list_installed_refs(installation, nullptr, &error);
        if (installed == nullptr) {
            if (error != nullptr) {
                g_error_free(error);
                error = nullptr;
            }
            continue;
        }
        for (guint index = 0; index < installed->len; ++index) {
            auto *ref = static_cast<FlatpakRef *>(g_ptr_array_index(installed, index));
            const QString name = QString::fromUtf8(flatpak_ref_get_name(ref));
            const QString branch = QString::fromUtf8(flatpak_ref_get_branch(ref));
            const qint64 installedSize =
                static_cast<qint64>(flatpak_installed_ref_get_installed_size(FLATPAK_INSTALLED_REF(ref)));
            if (name.endsWith(QLatin1String(".Locale"))) {
                const QString base = name.left(name.size() - 7);
                const QString key = installationId + QLatin1Char(':') + base + QLatin1Char(':') + branch;
                extensions[key] += installedSize;
                continue;
            }
            Ref entry;
            char *formatted = flatpak_ref_format_ref(ref);
            entry.key = installationId + QLatin1Char(':') + QString::fromUtf8(formatted);
            g_free(formatted);
            entry.id = name;
            entry.branch = branch;
            entry.installation = installationId;
            entry.user = isUser;
            entry.app = flatpak_ref_get_kind(ref) == FLATPAK_REF_KIND_APP;
            const char *appdata = flatpak_installed_ref_get_appdata_name(FLATPAK_INSTALLED_REF(ref));
            QString title = appdata != nullptr ? QString::fromUtf8(appdata) : name;
            if (!entry.app && !title.contains(branch)) {
                title = title + QLatin1Char(' ') + branch;
            }
            entry.name = title;
            entry.size = installedSize;
            refs_.append(entry);
        }
        g_ptr_array_unref(installed);
    }
    if (user != nullptr) {
        g_object_unref(user);
    }
    if (systems != nullptr) {
        g_ptr_array_unref(systems);
    }

    for (Ref &ref : refs_) {
        const QString key = ref.installation + QLatin1Char(':') + ref.id + QLatin1Char(':') + ref.branch;
        ref.size += extensions.value(key, 0);
    }
    std::sort(refs_.begin(), refs_.end(),
              [](const Ref &a, const Ref &b) { return a.name.toCaseFolded() < b.name.toCaseFolded(); });
#endif

    model_->removeRows(0, model_->rowCount());
    const QString home = QDir::homePath();
    for (const Ref &ref : refs_) {
        sizes_.insert(ref.key, ref.size);
        auto *name = new QStandardItem(ref.name);
        name->setData(ref.key, KeyRole);
        name->setData(ref.name, SortRole);
        name->setData(ref.size, SizeRole);
        name->setData(!ref.app, RuntimeRole);
        if (!ref.app) {
            QFont font = name->font();
            font.setItalic(true);
            name->setFont(font);
            name->setForeground(palette().color(QPalette::Disabled, QPalette::Text));
        }
        auto *type = new QStandardItem(ref.app ? sl::translate("App") : sl::translate("Runtime"));
        type->setData(type->text(), SortRole);
        auto *installation =
            new QStandardItem(ref.user ? sl::translate("User") : sl::translate("System"));
        installation->setData(installation->text(), SortRole);
        auto *size = new QStandardItem(formatSize(ref.size));
        size->setTextAlignment(Qt::AlignRight | Qt::AlignVCenter);
        size->setData(ref.size, SortRole);
        size->setData(ref.size, SizeRole);
        model_->appendRow({name, type, installation, size});
        rowItems_.insert(ref.key, qMakePair(name, size));
        if (ref.app) {
            const QString path = home + QLatin1String("/.var/app/") + ref.id;
            if (QFileInfo(path).isDir()) {
                owners_.insert(path, ref.key);
                pending_.insert(path);
            }
        }
    }

    for (const QString &key : selected) {
        const auto items = rowItems_.constFind(key);
        if (items != rowItems_.constEnd()) {
            const QModelIndex mapped = proxy_->mapFromSource(items.value().first->index());
            if (mapped.isValid()) {
                view_->selectionModel()->select(mapped,
                                                QItemSelectionModel::Select | QItemSelectionModel::Rows);
            }
        }
    }

    measurer_ = new Measurer(this);
    connect(measurer_, &Measurer::measured, this, &FlatpakView::onMeasured);
    QStringList paths = pending_.values();
    std::sort(paths.begin(), paths.end());
    spinner_->setVisible(!paths.isEmpty());
    measurer_->measure(paths);
    updateSummary();
}

void FlatpakView::onMeasured(const QString &path, qint64 size)
{
    const QString key = owners_.value(path);
    pending_.remove(path);
    if (!key.isEmpty() && size >= 0) {
        data_[key] = size;
        updateRow(key);
    }
    if (pending_.isEmpty()) {
        spinner_->setVisible(false);
    }
    updateSummary();
}

void FlatpakView::updateRow(const QString &key)
{
    const auto items = rowItems_.constFind(key);
    if (items == rowItems_.constEnd()) {
        return;
    }
    const qint64 total = sizes_.value(key, 0) + data_.value(key, 0);
    items.value().second->setText(formatSize(total));
    items.value().second->setData(total, SortRole);
    items.value().second->setData(total, SizeRole);
}

void FlatpakView::updateSummary()
{
    const QModelIndexList rows = view_->selectionModel()->selectedRows(0);
    if (!rows.isEmpty()) {
        qint64 size = 0;
        for (const QModelIndex &index : rows) {
            size += index.data(SizeRole).toLongLong();
        }
        summary_->setText(sl::translateN("%1 selected, %2", "%1 selected, %2", rows.size())
                              .arg(rows.size())
                              .arg(formatSize(size)));
        return;
    }
    int count = 0;
    qint64 size = 0;
    for (int row = 0; row < model_->rowCount(); ++row) {
        QStandardItem *name = model_->item(row, 0);
        if (!name->data(RuntimeRole).toBool()) {
            ++count;
        }
        size += name->data(SizeRole).toLongLong();
    }
    summary_->setText(sl::translateN("%1 app, %2", "%1 apps, %2", count).arg(count).arg(formatSize(size)));
}

void FlatpakView::stop()
{
    if (measurer_ != nullptr) {
        measurer_->stop();
    }
}

ChunkView *Flatpak::createView(StoragePage *page, std::function<void()> leave)
{
    return new FlatpakView(page, std::move(leave));
}
