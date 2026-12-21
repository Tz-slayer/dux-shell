#include "server/backend_runtime.hpp"

#include "brightness/logind_backend.hpp"
#include "loginctl/login1_client.hpp"

namespace dms::server {

BackendRuntime::BackendRuntime(std::string cliVersion, QObject* parent)
    : QObject(parent),
      server_(ipc::IpcServer::Config{.cliVersion = std::move(cliVersion)}) {
    server_.addCapability("dgop");
    procSampler_.registerRoutes(server_.router(), dgopWorker_);

    wlContext_ = std::make_unique<wayland::WlSharedContext>();
    wlContext_->connectDisplay(nullptr);

    gamma_ = std::make_unique<wayland::GammaManager>(wlContext_.get());
    gamma_->registerIpc(server_);

    wlrOutput_ = std::make_unique<wlroutput::WlrOutputManager>(wlContext_.get());
    wlrOutput_->registerIpc(server_);

    clipboard_ = std::make_unique<clipboard::ClipboardManager>(wlContext_.get());
    clipboard_->registerIpc(server_);

    brightness_ = std::make_unique<brightness::BrightnessManager>(
        "/sys/class", std::make_unique<brightness::LogindBackend>());
    brightness_->registerIpc(server_);

    evdev_ = std::make_unique<evdev::EvdevManager>("/dev/input", true);
    evdev_->registerIpc(server_);

    loginctl_ = std::make_unique<loginctl::LoginctlManager>(
        std::make_unique<loginctl::Login1DbusClient>());
    loginctl_->registerIpc(server_);

    freedesktop_ = std::make_unique<freedesktop::FreedeskManager>(
        std::make_unique<freedesktop::FreedeskDbusBackend>(), true);
    freedesktop_->registerIpc(server_);

    if (loginctl_->isAvailable()) {
        freedesktop_->setScreenLockActive(loginctl_->getState().locked);
        connect(
            loginctl_.get(),
            &loginctl::LoginctlManager::stateChanged,
            freedesktop_.get(),
            [this](const loginctl::SessionState& st) { freedesktop_->setScreenLockActive(st.locked); });
    }

    bluez_ = std::make_unique<bluez::BluezManager>(std::make_unique<bluez::BluezDbusBackend>());
    bluez_->registerIpc(server_);

    network_ = std::make_unique<network::NetworkManager>(std::make_unique<network::NetworkManagerDbusBackend>());
    network_->registerIpc(server_);

    appPicker_ = std::make_unique<apppicker::AppPickerManager>();
    appPicker_->registerIpc(server_);

    notifyActions_ = std::make_unique<notifyactions::NotifyActionsManager>(
        std::make_unique<notifyactions::DbusNotificationClient>());
    notifyActions_->registerIpc(server_);

    fcitx5_ = std::make_unique<fcitx5::Fcitx5Manager>(std::make_unique<fcitx5::Fcitx5DbusClient>());
    fcitx5_->registerIpc(server_);

    wellbeing_ = std::make_unique<wellbeing::WellbeingManager>();
    wellbeing_->registerIpc(server_);

    themeMode_ = std::make_unique<thememode::ThemeModeManager>();
    themeMode_->registerIpc(server_);

    wallpaper_ = std::make_unique<wallpaper::WallpaperManager>();
    wallpaper_->registerIpc(server_);

    depthscape_ = std::make_unique<depthscape::DepthscapeManager>();
    depthscape_->registerIpc(server_);

    location_ = std::make_unique<location::LocationManager>(std::make_unique<location::GeoClue2Backend>());
    location_->registerIpc(server_);

    tailscale_ = std::make_unique<tailscale::TailscaleManager>(
        std::make_unique<tailscale::UnixHttpTailscaleClient>());
    tailscale_->registerIpc(server_);

    auto namProvider = [this]() { return ensureNetworkAccessManager(); };
    weather_ = std::make_unique<weather::WeatherManager>(
        std::make_unique<weather::QtWeatherFetcher>(namProvider));
    weather_->registerIpc(server_);

    matugen_ = std::make_unique<matugen::MatugenManager>();
    matugen_->registerIpc(server_);

    mime_ = std::make_unique<mime::MimeManager>();
    mime_->registerIpc(server_);

    drives_ = std::make_unique<drives::DrivesManager>();
    drives_->registerIpc(server_);

    dbus_ = std::make_unique<dbus::DbusManager>();
    dbus_->registerIpc(server_);

    files_ = std::make_unique<files::FilesManager>();
    files_->registerIpc(server_);

    firewall_ = std::make_unique<firewall::FirewallManager>();
    firewall_->registerIpc(server_);

    registries_ = std::make_unique<plugins::RegistryManager>();
    registries_->registerIpc(server_);

    cups_ = std::make_unique<cups::CupsManager>(std::make_unique<cups::LibCupsBackend>());
    cups_->registerIpc(server_);

    lyrics_ = std::make_unique<lyrics::LyricsManager>(
        std::string{}, std::make_unique<lyrics::LrclibFetcher>(namProvider));
    lyrics_->registerIpc(server_);

    sysupdate_ = std::make_unique<sysupdate::SysupdateManager>(
        cliVersion, std::string{}, std::make_unique<sysupdate::LinuxSysupdateRunner>());
    sysupdate_->registerIpc(server_);

    trayRecovery_ = std::make_unique<trayrecovery::TrayRecoveryManager>(true);
    if (loginctl_) {
        connect(
            loginctl_.get(),
            &loginctl::LoginctlManager::stateChanged,
            trayRecovery_.get(),
            [this](const loginctl::SessionState& st) {
                trayRecovery_->notifyPrepareForSleep(st.preparingForSleep);
            });
    }

    rfkill_ = std::make_unique<rfkill::RfkillManager>();
    rfkill_->registerIpc(server_);

    globalShortcuts_ = std::make_unique<globalshortcuts::GlobalShortcutsManager>();
    globalShortcuts_->registerIpc(server_);
}

BackendRuntime::~BackendRuntime() {
    stop();
}

QNetworkAccessManager* BackendRuntime::ensureNetworkAccessManager() {
    if (sharedNam_ == nullptr) {
        sharedNam_ = new QNetworkAccessManager(this);
    }
    return sharedNam_;
}

bool BackendRuntime::listen(const std::string& socketPath) {
    return server_.listen(socketPath);
}

void BackendRuntime::stop() {
    server_.close();
    if (depthscape_) {
        depthscape_->stop();
    }
    if (evdev_) {
        evdev_->stop();
    }
    // Destroy Wayland proxy holders before closing wl_display to prevent use-after-free.
    clipboard_.reset();
    wlrOutput_.reset();
    gamma_.reset();
    if (wlContext_) {
        wlContext_->disconnectDisplay();
        wlContext_.reset();
    }
    dgopWorker_.stop();
}

}  // namespace dms::server
