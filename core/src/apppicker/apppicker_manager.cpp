#include "apppicker/apppicker_manager.hpp"

#include "mime/mime_manager.hpp"

namespace dms::apppicker {

void AppPickerManager::serializeEvent(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const OpenEvent& ev) {
    doc.addStr(obj, "target", ev.target);
    doc.addStr(obj, "requestType", ev.requestType);
    if (!ev.mimeType.empty()) {
        doc.addStr(obj, "mimeType", ev.mimeType);
    }
    if (!ev.categories.empty()) {
        yyjson_mut_val* arr = doc.newArr();
        for (const auto& c : ev.categories) {
            doc.arrAddStr(arr, c);
        }
        doc.addVal(obj, "categories", arr);
    }
}

void AppPickerManager::requestOpen(const OpenEvent& ev) {
    if (ipcServer_ == nullptr) {
        return;
    }
    ipcServer_->publishEvent("browser.open_requested", [&ev](ipc::JsonMutDoc& doc) {
        yyjson_mut_val* obj = doc.newObj();
        serializeEvent(doc, obj, ev);
        return obj;
    });
}

void AppPickerManager::registerIpc(ipc::IpcServer& server) {
    ipcServer_ = &server;
    server.addCapability("browser");

    auto handler = [this](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method != "apppicker.open" && req.method != "browser.open") {
            conn.respondError(req.id, "unknown method");
            return;
        }
        auto target = ipc::json::getStr(req.params, "target");
        if (!target.has_value()) {
            target = ipc::json::getStr(req.params, "url");
        }
        if (!target.has_value() || target->empty()) {
            conn.respondError(req.id, "invalid target parameter");
            return;
        }

        OpenEvent ev;
        ev.target.assign(*target);
        ev.requestType = std::string(ipc::json::getStr(req.params, "requestType").value_or("url"));
        if (auto mt = ipc::json::getStr(req.params, "mimeType")) {
            ev.mimeType = mime::MimeManager::stripMimeParams(*mt);
        }
        if (req.params != nullptr && yyjson_is_obj(req.params)) {
            if (yyjson_val* cats = yyjson_obj_get(req.params, "categories"); cats != nullptr && yyjson_is_arr(cats)) {
                size_t idx = 0, max = 0;
                yyjson_val* item = nullptr;
                yyjson_arr_foreach(cats, idx, max, item) {
                    if (yyjson_is_str(item)) {
                        ev.categories.emplace_back(yyjson_get_str(item), yyjson_get_len(item));
                    }
                }
            }
        }
        requestOpen(ev);
        conn.respondWith(req.id, [](ipc::JsonMutDoc& doc) { return yyjson_mut_str(doc.raw(), "ok"); });
    };

    server.router().handlePrefix("browser.", handler);
    server.router().handlePrefix("apppicker.", handler);
}

}  // namespace dms::apppicker
