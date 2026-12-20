#pragma once

#include "ipc/json_codec.hpp"

#include <cstdint>
#include <functional>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

namespace dms::ipc {

inline constexpr int kApiVersion = 46;

/// Preserves exact JSON ID type (absent, int64, uint64, or string) across request/response.
using RequestId = std::variant<std::monostate, int64_t, uint64_t, std::string>;

struct Request {
    RequestId id;
    std::string_view method;
    yyjson_val* params = nullptr;  // Valid for the lifetime of the request handler call.
};

struct ServerInfo {
    int apiVersion = kApiVersion;
    std::string cliVersion = "cpp-dev";
    std::vector<std::string> capabilities;
    std::vector<std::string> compatible;
};

class ConnWriter {
public:
    virtual ~ConnWriter() = default;

    /// Writes a pre-serialized NDJSON line to the client connection.
    /// Returns false if the connection is closed or backpressure limit was exceeded.
    virtual bool writeRawLine(std::string_view ndjsonLine) = 0;

    /// Returns true if the underlying connection is still writable.
    [[nodiscard]] virtual bool isOpen() const = 0;

    /// Stable per-connection ID within IpcServer for safe deferred/async replies (0 for mock writers).
    [[nodiscard]] virtual uint64_t connectionId() const noexcept { return 0; }

    /// Appends the preserved request ID into a mutable response object when present.
    static void addId(JsonMutDoc& doc, yyjson_mut_val* root, const RequestId& id) noexcept {
        if (std::holds_alternative<int64_t>(id)) {
            doc.addInt(root, "id", std::get<int64_t>(id));
        } else if (std::holds_alternative<uint64_t>(id)) {
            doc.addUInt(root, "id", std::get<uint64_t>(id));
        } else if (std::holds_alternative<std::string>(id)) {
            doc.addStr(root, "id", std::get<std::string>(id));
        }
    }

    bool respondError(const RequestId& id, std::string_view message) {
        JsonMutDoc doc;
        yyjson_mut_val* root = doc.setRootObj();
        addId(doc, root, id);
        doc.addStr(root, "error", message);
        return writeRawLine(doc.toNdjson());
    }

    template <typename BuildResultFn>
    bool respondWith(const RequestId& id, BuildResultFn&& buildResult) {
        JsonMutDoc doc;
        yyjson_mut_val* root = doc.setRootObj();
        addId(doc, root, id);
        yyjson_mut_val* result = buildResult(doc);
        if (result != nullptr) {
            doc.addVal(root, "result", result);
        }
        return writeRawLine(doc.toNdjson());
    }

    bool respondSuccess(const RequestId& id, std::string_view message = {}, std::string_view value = {}) {
        return respondWith(id, [&](JsonMutDoc& doc) {
            yyjson_mut_val* obj = doc.newObj();
            doc.addBool(obj, "success", true);
            if (!message.empty()) {
                doc.addStr(obj, "message", message);
            }
            if (!value.empty()) {
                doc.addStr(obj, "value", value);
            }
            return obj;
        });
    }
};

}  // namespace dms::ipc
