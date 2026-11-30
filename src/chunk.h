#pragma once

#include <QString>
#include <QStringList>
#include <QWidget>
#include <functional>
#include <optional>

class StoragePage;

constexpr qint64 MINIMUM_SYSTEM = 1000000000LL;
constexpr qint64 MINIMUM_SHOWN = 50000000LL;

class ChunkView : public QWidget
{
public:
    using QWidget::QWidget;
    ~ChunkView() override = default;
    virtual void load() = 0;
    virtual void stop() = 0;
};

struct CleanupAction {
    QString label;
    QString question;
    QString warning;
    QString button;
    std::function<int()> action;
};

class Chunk
{
public:
    virtual ~Chunk() = default;

    QString key;
    QString name;
    QString icon;
    QString color;
    qint64 minimum = MINIMUM_SHOWN;
    bool alwaysListed = false;
    QString root;
    QStringList paths;

    virtual QStringList detect(const QStringList &taken) = 0;
    virtual void click(StoragePage *page);
    virtual std::optional<QString> displaySize(qint64 size, const QStringList &paths) const;
    virtual std::optional<CleanupAction> cleanupAction(qint64 size, const QStringList &paths) const;
    virtual ChunkView *createView(StoragePage *page, std::function<void()> leave);
};

class Cache : public Chunk
{
public:
    Cache();
    QStringList detect(const QStringList &taken) override;
    std::optional<CleanupAction> cleanupAction(qint64 size, const QStringList &paths) const override;
};

class TempFiles : public Chunk
{
public:
    TempFiles();
    QStringList detect(const QStringList &taken) override;
    void click(StoragePage *page) override;
};

class SystemCache : public Chunk
{
public:
    SystemCache();
    QStringList detect(const QStringList &taken) override;
};

class Logs : public Chunk
{
public:
    Logs();
    QStringList detect(const QStringList &taken) override;
};

class Folder : public Chunk
{
public:
    Folder(const QString &path, const QString &name, bool isFolder);
    QStringList detect(const QStringList &taken) override;
    void click(StoragePage *page) override;

private:
    bool isFolder_ = false;
};

class Other : public Chunk
{
public:
    Other();
    QStringList detect(const QStringList &taken) override;
    void click(StoragePage *page) override;
};

class Hidden : public Chunk
{
public:
    Hidden();
    QStringList detect(const QStringList &taken) override;
    void click(StoragePage *page) override;

private:
    QStringList excluded_;
};

class Personal : public Chunk
{
public:
    Personal();
    QStringList detect(const QStringList &taken) override;
    void click(StoragePage *page) override;
};

class Snapshots : public Chunk
{
public:
    Snapshots();
    QStringList detect(const QStringList &taken) override;
    void click(StoragePage *page) override;
};

class Swap : public Chunk
{
public:
    Swap();
    QStringList detect(const QStringList &taken) override;
    void click(StoragePage *page) override;
};

class Trash : public Chunk
{
public:
    Trash();
    QStringList detect(const QStringList &taken) override;
    std::optional<QString> displaySize(qint64 size, const QStringList &paths) const override;
    std::optional<CleanupAction> cleanupAction(qint64 size, const QStringList &paths) const override;
    void click(StoragePage *page) override;

    static bool holdsFiles(const QStringList &folders);
};

class Flatpak : public Chunk
{
public:
    Flatpak();
    QStringList detect(const QStringList &taken) override;
    void click(StoragePage *page) override;
    ChunkView *createView(StoragePage *page, std::function<void()> leave) override;
};

class Steam : public Chunk
{
public:
    Steam();
    QStringList detect(const QStringList &taken) override;
    void click(StoragePage *page) override;
    ChunkView *createView(StoragePage *page, std::function<void()> leave) override;
};

// Helpers shared with the Steam and Flatpak views.
QStringList steamFolders();
bool flatpakAvailable();
