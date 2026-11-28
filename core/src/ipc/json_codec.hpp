#pragma once

#include <yyjson.h>

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <string_view>

namespace dms::ipc {

/// RAII owner for an immutable parsed yyjson document.
/// Chosen over QJsonDocument to avoid UTF-16 conversions and DOM heap overhead on hot IPC paths.
class JsonDoc {
public:
    JsonDoc() = default;
    explicit JsonDoc(yyjson_doc* doc) noexcept : doc_(doc) {}
    ~JsonDoc() { reset(); }

    JsonDoc(const JsonDoc&) = delete;
    JsonDoc& operator=(const JsonDoc&) = delete;

    JsonDoc(JsonDoc&& other) noexcept : doc_(other.doc_) { other.doc_ = nullptr; }
    JsonDoc& operator=(JsonDoc&& other) noexcept {
        if (this != &other) {
            reset();
            doc_ = other.doc_;
            other.doc_ = nullptr;
        }
        return *this;
    }

    static JsonDoc parse(std::string_view input, yyjson_read_err* err = nullptr) noexcept {
        if (input.empty()) {
            return {};
        }
        return JsonDoc(yyjson_read_opts(
            const_cast<char*>(input.data()), input.size(), YYJSON_READ_NOFLAG, nullptr, err));
    }

    void reset() noexcept {
        if (doc_ != nullptr) {
            yyjson_doc_free(doc_);
            doc_ = nullptr;
        }
    }

    [[nodiscard]] bool valid() const noexcept { return doc_ != nullptr; }
    [[nodiscard]] yyjson_val* root() const noexcept { return yyjson_doc_get_root(doc_); }

private:
    yyjson_doc* doc_ = nullptr;
};

/// RAII owner for a mutable yyjson document used to serialize IPC responses with minimal allocations.
class JsonMutDoc {
public:
    JsonMutDoc() noexcept : doc_(yyjson_mut_doc_new(nullptr)) {}
    ~JsonMutDoc() { reset(); }

    JsonMutDoc(const JsonMutDoc&) = delete;
    JsonMutDoc& operator=(const JsonMutDoc&) = delete;

    JsonMutDoc(JsonMutDoc&& other) noexcept : doc_(other.doc_) { other.doc_ = nullptr; }
    JsonMutDoc& operator=(JsonMutDoc&& other) noexcept {
        if (this != &other) {
            reset();
            doc_ = other.doc_;
            other.doc_ = nullptr;
        }
        return *this;
    }

    void reset() noexcept {
        if (doc_ != nullptr) {
            yyjson_mut_doc_free(doc_);
            doc_ = nullptr;
        }
    }

    [[nodiscard]] yyjson_mut_doc* raw() const noexcept { return doc_; }

    yyjson_mut_val* setRootObj() noexcept {
        yyjson_mut_val* obj = yyjson_mut_obj(doc_);
        yyjson_mut_doc_set_root(doc_, obj);
        return obj;
    }

    yyjson_mut_val* newObj() noexcept { return yyjson_mut_obj(doc_); }
    yyjson_mut_val* newArr() noexcept { return yyjson_mut_arr(doc_); }

    void addStr(yyjson_mut_val* obj, const char* key, std::string_view val) noexcept {
        yyjson_mut_obj_add_strncpy(doc_, obj, key, val.data(), val.size());
    }

    void addStaticStr(yyjson_mut_val* obj, const char* key, const char* val) noexcept {
        yyjson_mut_obj_add_str(doc_, obj, key, val);
    }

    void addBool(yyjson_mut_val* obj, const char* key, bool val) noexcept {
        yyjson_mut_obj_add_bool(doc_, obj, key, val);
    }

    void addInt(yyjson_mut_val* obj, const char* key, int64_t val) noexcept {
        yyjson_mut_obj_add_sint(doc_, obj, key, val);
    }

    void addUInt(yyjson_mut_val* obj, const char* key, uint64_t val) noexcept {
        yyjson_mut_obj_add_uint(doc_, obj, key, val);
    }

    void addDouble(yyjson_mut_val* obj, const char* key, double val) noexcept {
        yyjson_mut_obj_add_real(doc_, obj, key, val);
    }

    void addVal(yyjson_mut_val* obj, const char* key, yyjson_mut_val* val) noexcept {
        yyjson_mut_obj_add_val(doc_, obj, key, val);
    }

    void arrAddStr(yyjson_mut_val* arr, std::string_view val) noexcept {
        yyjson_mut_arr_add_strncpy(doc_, arr, val.data(), val.size());
    }

    void arrAddVal(yyjson_mut_val* arr, yyjson_mut_val* val) noexcept {
        yyjson_mut_arr_append(arr, val);
    }

    /// Serializes the document as compact NDJSON terminated with '\n'.
    [[nodiscard]] std::string toNdjson() const {
        size_t len = 0;
        char* raw = yyjson_mut_write(doc_, YYJSON_WRITE_NOFLAG, &len);
        if (raw == nullptr) {
            raw = yyjson_mut_write(doc_, YYJSON_WRITE_ALLOW_INVALID_UNICODE, &len);
            if (raw == nullptr) {
                return {};
            }
        }
        std::string out;
        out.reserve(len + 1);
        out.append(raw, len);
        out.push_back('\n');
        std::free(raw);
        return out;
    }

private:
    yyjson_mut_doc* doc_ = nullptr;
};

namespace json {

inline std::optional<std::string_view> getStr(yyjson_val* obj, const char* key) noexcept {
    if (obj == nullptr || !yyjson_is_obj(obj)) {
        return std::nullopt;
    }
    yyjson_val* v = yyjson_obj_get(obj, key);
    if (v == nullptr || !yyjson_is_str(v)) {
        return std::nullopt;
    }
    return std::string_view(yyjson_get_str(v), yyjson_get_len(v));
}

inline std::optional<int64_t> getInt(yyjson_val* obj, const char* key) noexcept {
    if (obj == nullptr || !yyjson_is_obj(obj)) {
        return std::nullopt;
    }
    yyjson_val* v = yyjson_obj_get(obj, key);
    if (v == nullptr) {
        return std::nullopt;
    }
    if (yyjson_is_sint(v)) {
        return yyjson_get_sint(v);
    }
    if (yyjson_is_uint(v)) {
        uint64_t u = yyjson_get_uint(v);
        if (u <= static_cast<uint64_t>(INT64_MAX)) {
            return static_cast<int64_t>(u);
        }
    }
    if (yyjson_is_real(v)) {
        return static_cast<int64_t>(yyjson_get_real(v));
    }
    return std::nullopt;
}

inline std::optional<double> getDouble(yyjson_val* obj, const char* key) noexcept {
    if (obj == nullptr || !yyjson_is_obj(obj)) {
        return std::nullopt;
    }
    yyjson_val* v = yyjson_obj_get(obj, key);
    if (v == nullptr || !yyjson_is_num(v)) {
        return std::nullopt;
    }
    return yyjson_get_num(v);
}

inline std::optional<bool> getBool(yyjson_val* obj, const char* key) noexcept {
    if (obj == nullptr || !yyjson_is_obj(obj)) {
        return std::nullopt;
    }
    yyjson_val* v = yyjson_obj_get(obj, key);
    if (v == nullptr || !yyjson_is_bool(v)) {
        return std::nullopt;
    }
    return yyjson_get_bool(v);
}

}  // namespace json

}  // namespace dms::ipc
