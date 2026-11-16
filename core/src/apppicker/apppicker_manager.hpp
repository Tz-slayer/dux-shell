#pragma once

#include "ipc/ipc_server.hpp"

#include <string>
#include <vector>

namespace dms::apppicker {

struct OpenEvent {
    std::string target;
    std::string requestType = "url";
    std::string mimeType;
    std::vector<std::string> categories;
};

/// Broadcasts apppicker.open / browser.open requests to subscribed QML shell instances.
class AppPickerManager {
public:
    void requestOpen(const OpenEvent& ev);
    void registerIpc(ipc::IpcServer& server);

    static void serializeEvent(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const OpenEvent& ev);

private:
    ipc::IpcServer* ipcServer_ = nullptr;
};

}  // namespace dms::apppicker
