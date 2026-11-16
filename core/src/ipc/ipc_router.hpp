#pragma once

#include "ipc/ipc_types.hpp"

#include <functional>
#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

namespace dms::ipc {

using Handler = std::function<void(ConnWriter& conn, const Request& req)>;

struct TransparentStringHash {
    using is_transparent = void;
    size_t operator()(std::string_view sv) const noexcept { return std::hash<std::string_view>{}(sv); }
    size_t operator()(const std::string& s) const noexcept { return std::hash<std::string_view>{}(s); }
};

/// Routes exact IPC method names and longest-matching method prefixes with zero lookup allocations.
class IpcRouter {
public:
    void handle(std::string method, Handler handler);
    void handlePrefix(std::string prefix, Handler handler);

    /// Dispatches the request to an exact route, longest prefix route, or replies with unknown method.
    void dispatch(ConnWriter& conn, const Request& req) const;

private:
    struct PrefixRoute {
        std::string prefix;
        Handler handler;
    };

    std::unordered_map<std::string, Handler, TransparentStringHash, std::equal_to<>> exactRoutes_;
    std::vector<PrefixRoute> prefixRoutes_;
};

}  // namespace dms::ipc
