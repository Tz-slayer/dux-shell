#pragma once

#include <QObject>
#include <QSocketNotifier>

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

struct wl_display;
struct wl_registry;

namespace dms::wayland {

/// Single shared Wayland client connection integrated directly into Qt's event loop via QSocketNotifier.
/// Avoids spinning extra actor/reader threads and handles wl_display_prepare_read safely.
class WlSharedContext : public QObject {
    Q_OBJECT

public:
    using GlobalAddedFn = std::function<void(wl_registry* registry, uint32_t name, const char* interface, uint32_t version)>;
    using GlobalRemovedFn = std::function<void(uint32_t name)>;

    explicit WlSharedContext(QObject* parent = nullptr);
    ~WlSharedContext() override;

    WlSharedContext(const WlSharedContext&) = delete;
    WlSharedContext& operator=(const WlSharedContext&) = delete;

    bool connectDisplay(const char* displayName = nullptr);
    void disconnectDisplay();

    [[nodiscard]] bool isConnected() const noexcept { return display_ != nullptr; }
    [[nodiscard]] wl_display* display() const noexcept { return display_; }
    [[nodiscard]] wl_registry* registry() const noexcept { return registry_; }

    /// Registers global bind/remove listeners; replays already-seen globals if already connected.
    void addGlobalListener(GlobalAddedFn onAdd, GlobalRemovedFn onRemove = {});

    void roundtrip();
    void flush();

signals:
    void fatalError(const QString& message);

private:
    struct ListenerEntry {
        GlobalAddedFn onAdd;
        GlobalRemovedFn onRemove;
    };
    struct KnownGlobal {
        uint32_t name = 0;
        std::string interface;
        uint32_t version = 0;
    };

    static void onRegistryGlobal(
        void* data, wl_registry* registry, uint32_t name, const char* interface, uint32_t version);
    static void onRegistryGlobalRemove(void* data, wl_registry* registry, uint32_t name);

    void onDisplayReadable();

    wl_display* display_ = nullptr;
    wl_registry* registry_ = nullptr;
    std::unique_ptr<QSocketNotifier> readNotifier_;
    std::vector<ListenerEntry> listeners_;
    std::vector<KnownGlobal> knownGlobals_;
};

}  // namespace dms::wayland
