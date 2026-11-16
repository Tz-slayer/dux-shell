#include "evdev/evdev_manager.hpp"

#include <QTimer>

#include <fcntl.h>
#include <libevdev/libevdev.h>
#include <linux/input-event-codes.h>
#include <sys/inotify.h>
#include <unistd.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <filesystem>

namespace fs = std::filesystem;

namespace dms::evdev {

namespace {

bool containsCaseInsensitive(std::string_view haystack, std::string_view needle) noexcept {
    if (needle.empty() || haystack.size() < needle.size()) {
        return false;
    }
    auto it = std::search(haystack.begin(), haystack.end(), needle.begin(), needle.end(), [](char a, char b) {
        return std::tolower(static_cast<unsigned char>(a)) == std::tolower(static_cast<unsigned char>(b));
    });
    return it != haystack.end();
}

bool isPhysicalKeyboard(libevdev* dev) noexcept {
    if (dev == nullptr) {
        return false;
    }
    const char* rawName = libevdev_get_name(dev);
    if (rawName != nullptr && EvdevManager::isKeyboardName(rawName)) {
        return true;
    }
    return libevdev_has_event_type(dev, EV_KEY) && libevdev_has_event_code(dev, EV_KEY, KEY_A) &&
           libevdev_has_event_code(dev, EV_KEY, KEY_Z) && libevdev_has_event_code(dev, EV_KEY, KEY_ENTER);
}

}  // namespace

EvdevManager::KeyboardHandle::~KeyboardHandle() {
    notifier.reset();
    if (dev != nullptr) {
        libevdev_free(dev);
        dev = nullptr;
    }
    if (fd >= 0) {
        ::close(fd);
        fd = -1;
    }
}

EvdevManager::EvdevManager(std::string inputDir, bool autoStart, QObject* parent)
    : QObject(parent), inputDir_(std::move(inputDir)) {
    if (autoStart) {
        start();
    }
}

EvdevManager::~EvdevManager() {
    stop();
}

bool EvdevManager::isKeyboardName(std::string_view name) noexcept {
    if (containsCaseInsensitive(name, "keyboard") || containsCaseInsensitive(name, "kbd")) {
        return true;
    }
    return containsCaseInsensitive(name, "input") && containsCaseInsensitive(name, "key");
}

bool EvdevManager::start() {
    stop();

    std::error_code ec;
    if (fs::exists(inputDir_, ec)) {
        for (const auto& entry : fs::directory_iterator(inputDir_, ec)) {
            if (ec) {
                break;
            }
            const std::string fname = entry.path().filename().string();
            if (fname.starts_with("event")) {
                tryAttachDevice(entry.path().string());
            }
        }
    }

    inotifyFd_ = ::inotify_init1(IN_NONBLOCK | IN_CLOEXEC);
    if (inotifyFd_ >= 0) {
        inotifyWd_ = ::inotify_add_watch(inotifyFd_, inputDir_.c_str(), IN_CREATE | IN_DELETE);
        if (inotifyWd_ >= 0) {
            inotifyNotifier_ = std::make_unique<QSocketNotifier>(inotifyFd_, QSocketNotifier::Read, this);
            connect(inotifyNotifier_.get(), &QSocketNotifier::activated, this, &EvdevManager::onInotifyReadable);
        } else {
            ::close(inotifyFd_);
            inotifyFd_ = -1;
        }
    }

    state_.available = !devices_.empty();
    return state_.available;
}

void EvdevManager::stop() {
    inotifyNotifier_.reset();
    if (inotifyFd_ >= 0) {
        if (inotifyWd_ >= 0) {
            ::inotify_rm_watch(inotifyFd_, inotifyWd_);
            inotifyWd_ = -1;
        }
        ::close(inotifyFd_);
        inotifyFd_ = -1;
    }
    devices_.clear();
    state_ = State{};
}

bool EvdevManager::tryAttachDevice(const std::string& path) {
    if (devices_.find(path) != devices_.end()) {
        return true;
    }

    const int fd = ::open(path.c_str(), O_RDONLY | O_NONBLOCK | O_CLOEXEC);
    if (fd < 0) {
        return false;
    }

    libevdev* dev = nullptr;
    if (libevdev_new_from_fd(fd, &dev) < 0 || !isPhysicalKeyboard(dev)) {
        if (dev != nullptr) {
            libevdev_free(dev);
        }
        ::close(fd);
        return false;
    }

    auto handle = std::make_unique<KeyboardHandle>();
    handle->fd = fd;
    handle->dev = dev;
    handle->notifier = std::make_unique<QSocketNotifier>(fd, QSocketNotifier::Read, this);
    connect(handle->notifier.get(), &QSocketNotifier::activated, this, [this, path]() { onDeviceReadable(path); });

    bool caps = state_.capsLock;
    bool num = state_.numLock;
    if (libevdev_has_event_code(dev, EV_LED, LED_CAPSL)) {
        caps = libevdev_get_event_value(dev, EV_LED, LED_CAPSL) != 0;
    }
    if (libevdev_has_event_code(dev, EV_LED, LED_NUML)) {
        num = libevdev_get_event_value(dev, EV_LED, LED_NUML) != 0;
    }

    devices_.emplace(path, std::move(handle));
    state_.available = true;
    updateLockState(caps, num);
    return true;
}

void EvdevManager::detachDevice(const std::string& path) {
    if (devices_.erase(path) == 0) {
        return;
    }
    const bool nowAvail = !devices_.empty();
    if (state_.available != nowAvail) {
        state_.available = nowAvail;
        publishCurrentState();
    }
}

void EvdevManager::onDeviceReadable(const std::string& path) {
    auto it = devices_.find(path);
    if (it == devices_.end() || it->second->dev == nullptr) {
        return;
    }

    input_event ev{};
    unsigned int flags = LIBEVDEV_READ_FLAG_NORMAL;
    while (true) {
        const int rc = libevdev_next_event(it->second->dev, flags, &ev);
        if (rc == LIBEVDEV_READ_STATUS_SYNC) {
            flags = LIBEVDEV_READ_FLAG_SYNC;
            handleInputEvent(ev.type, ev.code, ev.value);
            continue;
        }
        if (rc == LIBEVDEV_READ_STATUS_SUCCESS) {
            flags = LIBEVDEV_READ_FLAG_NORMAL;
            handleInputEvent(ev.type, ev.code, ev.value);
            continue;
        }
        if (rc == -EAGAIN) {
            break;
        }
        // Device disconnected or read error (-ENODEV, etc.).
        detachDevice(path);
        break;
    }
}

void EvdevManager::onInotifyReadable() {
    if (inotifyFd_ < 0) {
        return;
    }

    alignas(inotify_event) std::array<char, 4096> buf{};
    while (true) {
        const ssize_t n = ::read(inotifyFd_, buf.data(), buf.size());
        if (n <= 0) {
            break;
        }
        ssize_t offset = 0;
        while (offset < n) {
            const auto* ev = reinterpret_cast<const inotify_event*>(buf.data() + offset);
            if (ev->len > 0) {
                const std::string_view fname(ev->name);
                if (fname.starts_with("event")) {
                    const std::string fullPath = inputDir_ + "/" + std::string(fname);
                    if (ev->mask & IN_CREATE) {
                        // Brief settle delay mirrors udev node permission setup without blocking event loop.
                        QTimer::singleShot(100, this, [this, fullPath]() { tryAttachDevice(fullPath); });
                    } else if (ev->mask & IN_DELETE) {
                        detachDevice(fullPath);
                    }
                }
            }
            offset += static_cast<ssize_t>(sizeof(inotify_event) + ev->len);
        }
    }
}

void EvdevManager::handleInputEvent(uint16_t type, uint16_t code, int32_t value) {
    if (type == EV_LED) {
        if (code == LED_CAPSL) {
            updateLockState(value != 0, state_.numLock);
        } else if (code == LED_NUML) {
            updateLockState(state_.capsLock, value != 0);
        }
        return;
    }

    if (type == EV_KEY && value == 1) {
        if (code == KEY_CAPSLOCK) {
            updateLockState(!state_.capsLock, state_.numLock);
        } else if (code == KEY_NUMLOCK) {
            updateLockState(state_.capsLock, !state_.numLock);
        }
    }
}

void EvdevManager::updateLockState(bool capsLock, bool numLock) {
    if (state_.capsLock == capsLock && state_.numLock == numLock) {
        return;
    }
    state_.capsLock = capsLock;
    state_.numLock = numLock;
    publishCurrentState();
}

void EvdevManager::publishCurrentState() {
    if (ipcServer_ == nullptr) {
        return;
    }
    const State snapshot = state_;
    ipcServer_->publishEvent("evdev", [&snapshot](ipc::JsonMutDoc& doc) {
        yyjson_mut_val* obj = doc.newObj();
        serializeState(doc, obj, snapshot);
        return obj;
    });
}

void EvdevManager::serializeState(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const State& state) {
    doc.addBool(obj, "available", state.available);
    doc.addBool(obj, "capsLock", state.capsLock);
    doc.addBool(obj, "numLock", state.numLock);
}

void EvdevManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    if (state_.available) {
        server.addCapability("evdev");
    }

    server.registerSubscriptionService("evdev", [this](ipc::JsonMutDoc& doc) {
        const State snapshot = getState();
        yyjson_mut_val* obj = doc.newObj();
        serializeState(doc, obj, snapshot);
        return obj;
    });

    server.router().handlePrefix("evdev.", [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method == "evdev.getState") {
            const State snapshot = getState();
            conn.respondWith(req.id, [&snapshot](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeState(doc, obj, snapshot);
                return obj;
            });
            return;
        }
        conn.respondError(req.id, "unknown method: " + std::string(req.method));
    });
}

}  // namespace dms::evdev
