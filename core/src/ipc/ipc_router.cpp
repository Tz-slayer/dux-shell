#include "ipc/ipc_router.hpp"

#include <algorithm>
#include <string>

namespace dms::ipc {

void IpcRouter::handle(std::string method, Handler handler) {
    exactRoutes_.insert_or_assign(std::move(method), std::move(handler));
}

void IpcRouter::handlePrefix(std::string prefix, Handler handler) {
    for (auto& route : prefixRoutes_) {
        if (route.prefix == prefix) {
            route.handler = std::move(handler);
            return;
        }
    }
    prefixRoutes_.push_back(PrefixRoute{std::move(prefix), std::move(handler)});
    // Sort longest prefix first so more specific namespaces always match before catch-all "".
    std::sort(prefixRoutes_.begin(), prefixRoutes_.end(), [](const PrefixRoute& a, const PrefixRoute& b) {
        return a.prefix.size() > b.prefix.size();
    });
}

void IpcRouter::dispatch(ConnWriter& conn, const Request& req) const {
    if (auto it = exactRoutes_.find(req.method); it != exactRoutes_.end()) {
        it->second(conn, req);
        return;
    }

    for (const auto& route : prefixRoutes_) {
        if (req.method.starts_with(route.prefix)) {
            route.handler(conn, req);
            return;
        }
    }

    conn.respondError(req.id, std::string("unknown method: ") + std::string(req.method));
}

}  // namespace dms::ipc
