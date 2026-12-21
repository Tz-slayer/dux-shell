#pragma once

#include "apppicker/apppicker_manager.hpp"
#include "bluez/bluez_manager.hpp"
#include "brightness/brightness_manager.hpp"
#include "clipboard/clipboard_manager.hpp"
#include "cups/cups_manager.hpp"
#include "dbus/dbus_manager.hpp"
#include "depthscape/depthscape_manager.hpp"
#include "dgop/low_prio_worker.hpp"
#include "dgop/proc_sampler.hpp"
#include "drives/drives_manager.hpp"
#include "evdev/evdev_manager.hpp"
#include "fcitx5/fcitx5_manager.hpp"
#include "files/files_manager.hpp"
#include "firewall/firewall_manager.hpp"
#include "freedesktop/freedesktop_manager.hpp"
#include "globalshortcuts/globalshortcuts_manager.hpp"
#include "ipc/ipc_server.hpp"
#include "location/location_manager.hpp"
#include "loginctl/loginctl_manager.hpp"
#include "lyrics/lyrics_manager.hpp"
#include "matugen/matugen_manager.hpp"
#include "mime/mime_manager.hpp"
#include "network/network_manager.hpp"
#include "notifyactions/notifyactions_manager.hpp"
#include "plugins/registry_manager.hpp"
#include "rfkill/rfkill_manager.hpp"
#include "sysupdate/sysupdate_manager.hpp"
#include "tailscale/tailscale_manager.hpp"
#include "thememode/thememode_manager.hpp"
#include "trayrecovery/trayrecovery_manager.hpp"
#include "wallpaper/wallpaper_manager.hpp"
#include "wayland/gamma_manager.hpp"
#include "wayland/wl_shared_context.hpp"
#include "weather/weather_manager.hpp"
#include "wellbeing/wellbeing_manager.hpp"
#include "wlroutput/wlroutput_manager.hpp"

#include <QNetworkAccessManager>
#include <QObject>

#include <memory>
#include <string>

namespace dms::server {

/// Composes all C++ backend managers, Wayland/D-Bus bridges, and IPC routes inside one event loop.
class BackendRuntime : public QObject {
    Q_OBJECT

public:
    explicit BackendRuntime(std::string cliVersion = "0.5.0-cpp", QObject* parent = nullptr);
    ~BackendRuntime() override;

    bool listen(const std::string& socketPath);
    void stop();

    [[nodiscard]] ipc::IpcServer& server() noexcept { return server_; }

private:
    QNetworkAccessManager* ensureNetworkAccessManager();

    QNetworkAccessManager* sharedNam_ = nullptr;
    ipc::IpcServer server_;
    dgop::LowPrioWorker dgopWorker_;
    dgop::ProcSampler procSampler_;
    std::unique_ptr<wayland::WlSharedContext> wlContext_;
    std::unique_ptr<wayland::GammaManager> gamma_;
    std::unique_ptr<wlroutput::WlrOutputManager> wlrOutput_;
    std::unique_ptr<clipboard::ClipboardManager> clipboard_;
    std::unique_ptr<brightness::BrightnessManager> brightness_;
    std::unique_ptr<evdev::EvdevManager> evdev_;
    std::unique_ptr<loginctl::LoginctlManager> loginctl_;
    std::unique_ptr<freedesktop::FreedeskManager> freedesktop_;
    std::unique_ptr<bluez::BluezManager> bluez_;
    std::unique_ptr<network::NetworkManager> network_;
    std::unique_ptr<apppicker::AppPickerManager> appPicker_;
    std::unique_ptr<notifyactions::NotifyActionsManager> notifyActions_;
    std::unique_ptr<fcitx5::Fcitx5Manager> fcitx5_;
    std::unique_ptr<wellbeing::WellbeingManager> wellbeing_;
    std::unique_ptr<thememode::ThemeModeManager> themeMode_;
    std::unique_ptr<wallpaper::WallpaperManager> wallpaper_;
    std::unique_ptr<depthscape::DepthscapeManager> depthscape_;
    std::unique_ptr<location::LocationManager> location_;
    std::unique_ptr<tailscale::TailscaleManager> tailscale_;
    std::unique_ptr<weather::WeatherManager> weather_;
    std::unique_ptr<matugen::MatugenManager> matugen_;
    std::unique_ptr<mime::MimeManager> mime_;
    std::unique_ptr<drives::DrivesManager> drives_;
    std::unique_ptr<dbus::DbusManager> dbus_;
    std::unique_ptr<files::FilesManager> files_;
    std::unique_ptr<firewall::FirewallManager> firewall_;
    std::unique_ptr<plugins::RegistryManager> registries_;
    std::unique_ptr<cups::CupsManager> cups_;
    std::unique_ptr<lyrics::LyricsManager> lyrics_;
    std::unique_ptr<sysupdate::SysupdateManager> sysupdate_;
    std::unique_ptr<trayrecovery::TrayRecoveryManager> trayRecovery_;
    std::unique_ptr<rfkill::RfkillManager> rfkill_;
    std::unique_ptr<globalshortcuts::GlobalShortcutsManager> globalShortcuts_;
};

}  // namespace dms::server
