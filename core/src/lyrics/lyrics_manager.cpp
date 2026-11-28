#include "lyrics/lyrics_manager.hpp"

#include <QByteArray>
#include <QCryptographicHash>
#include <QNetworkReply>
#include <QNetworkRequest>
#include <QSaveFile>
#include <QUrl>
#include <QUrlQuery>

#include <algorithm>
#include <cctype>
#include <charconv>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <optional>

namespace fs = std::filesystem;

namespace dms::lyrics {

namespace {

std::string resolveDefaultCacheDir() {
    if (const char* xdg = std::getenv("XDG_CACHE_HOME"); xdg != nullptr && xdg[0] != '\0') {
        return std::string(xdg) + "/dms/lyrics";
    }
    if (const char* home = std::getenv("HOME"); home != nullptr && home[0] != '\0') {
        return std::string(home) + "/.cache/dms/lyrics";
    }
    return "/tmp/dms/lyrics";
}

std::string toLowerTrim(std::string_view sv) {
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.front()))) {
        sv.remove_prefix(1);
    }
    while (!sv.empty() && std::isspace(static_cast<unsigned char>(sv.back()))) {
        sv.remove_suffix(1);
    }
    std::string out(sv);
    std::transform(out.begin(), out.end(), out.begin(), [](unsigned char c) { return static_cast<char>(std::tolower(c)); });
    return out;
}

std::string readFileString(const fs::path& p) {
    std::ifstream in(p);
    if (!in.is_open()) {
        return {};
    }
    return std::string((std::istreambuf_iterator<char>(in)), std::istreambuf_iterator<char>());
}

std::optional<double> parseTimestampTag(std::string_view tag) noexcept {
    // Expected forms: "mm:ss.xx", "mm:ss.xxx", "mm:ss:xx", or "mm:ss".
    const size_t colon = tag.find(':');
    if (colon == std::string_view::npos || colon == 0) {
        return std::nullopt;
    }
    int mins = 0;
    auto [mp, mec] = std::from_chars(tag.data(), tag.data() + colon, mins);
    if (mec != std::errc{} || mp != tag.data() + colon || mins < 0) {
        return std::nullopt;
    }
    const std::string_view rest = tag.substr(colon + 1);
    double secs = 0.0;
    const size_t sep = rest.find_first_of(".:");
    if (sep == std::string_view::npos) {
        int s = 0;
        auto [sp, sec] = std::from_chars(rest.data(), rest.data() + rest.size(), s);
        if (sec != std::errc{} || sp != rest.data() + rest.size() || s < 0) {
            return std::nullopt;
        }
        secs = static_cast<double>(s);
    } else {
        int s = 0;
        int frac = 0;
        auto [sp, sec] = std::from_chars(rest.data(), rest.data() + sep, s);
        if (sec != std::errc{} || sp != rest.data() + sep || s < 0) {
            return std::nullopt;
        }
        const std::string_view fracView = rest.substr(sep + 1);
        if (!fracView.empty()) {
            auto [fp, fec] = std::from_chars(fracView.data(), fracView.data() + fracView.size(), frac);
            if (fec != std::errc{} || fp != fracView.data() + fracView.size() || frac < 0) {
                return std::nullopt;
            }
            double denom = 1.0;
            for (size_t i = 0; i < fracView.size(); ++i) {
                denom *= 10.0;
            }
            secs = static_cast<double>(s) + static_cast<double>(frac) / denom;
        } else {
            secs = static_cast<double>(s);
        }
    }
    return static_cast<double>(mins) * 60.0 + secs;
}

std::string sidecarPathForUrl(std::string_view fileUrl) {
    if (fileUrl.empty()) {
        return {};
    }
    std::string localPath;
    if (fileUrl.starts_with("file://")) {
        const QUrl u(QString::fromUtf8(fileUrl.data(), static_cast<qsizetype>(fileUrl.size())));
        localPath = u.toLocalFile().toStdString();
    } else if (fileUrl.front() == '/') {
        localPath.assign(fileUrl);
    } else {
        return {};
    }
    if (localPath.empty()) {
        return {};
    }
    fs::path p(localPath);
    p.replace_extension(".lrc");
    return p.string();
}

void serializeLyricsResult(ipc::JsonMutDoc& doc, yyjson_mut_val* obj, const LyricsResult& res) {
    doc.addBool(obj, "found", res.found);
    doc.addBool(obj, "instrumental", res.instrumental);
    if (!res.source.empty()) {
        doc.addStr(obj, "source", res.source);
    }
    yyjson_mut_val* syncedArr = doc.newArr();
    for (const auto& line : res.synced) {
        yyjson_mut_val* lo = doc.newObj();
        doc.addDouble(lo, "t", line.t);
        if (line.e > line.t) {
            doc.addDouble(lo, "e", line.e);
        }
        doc.addStr(lo, "x", line.x);
        doc.arrAddVal(syncedArr, lo);
    }
    doc.addVal(obj, "synced", syncedArr);
    doc.addStr(obj, "plain", res.plain);

    yyjson_mut_val* attr = doc.newObj();
    if (!res.attribution.name.empty()) {
        doc.addStr(attr, "name", res.attribution.name);
    }
    if (!res.attribution.url.empty()) {
        doc.addStr(attr, "url", res.attribution.url);
    }
    if (!res.attribution.text.empty()) {
        doc.addStr(attr, "text", res.attribution.text);
    }
    doc.addVal(obj, "attribution", attr);
}

std::optional<LyricsResult> deserializeLyricsJson(const std::string& raw) {
    auto doc = ipc::JsonDoc::parse(raw);
    if (!doc.valid() || !yyjson_is_obj(doc.root())) {
        return std::nullopt;
    }
    LyricsResult r;
    r.found = ipc::json::getBool(doc.root(), "found").value_or(false);
    r.instrumental = ipc::json::getBool(doc.root(), "instrumental").value_or(false);
    r.source = std::string(ipc::json::getStr(doc.root(), "source").value_or(""));
    r.plain = std::string(ipc::json::getStr(doc.root(), "plain").value_or(""));

    if (yyjson_val* synced = yyjson_obj_get(doc.root(), "synced"); synced && yyjson_is_arr(synced)) {
        size_t idx = 0, max = 0;
        yyjson_val* item = nullptr;
        yyjson_arr_foreach(synced, idx, max, item) {
            if (!yyjson_is_obj(item)) {
                continue;
            }
            LyricLine line;
            line.t = ipc::json::getDouble(item, "t").value_or(0.0);
            line.e = ipc::json::getDouble(item, "e").value_or(0.0);
            line.x = std::string(ipc::json::getStr(item, "x").value_or(""));
            r.synced.push_back(std::move(line));
        }
    }
    if (yyjson_val* attr = yyjson_obj_get(doc.root(), "attribution"); attr && yyjson_is_obj(attr)) {
        r.attribution.name = std::string(ipc::json::getStr(attr, "name").value_or(""));
        r.attribution.url = std::string(ipc::json::getStr(attr, "url").value_or(""));
        r.attribution.text = std::string(ipc::json::getStr(attr, "text").value_or(""));
    }
    return r;
}

}  // namespace

LrclibFetcher::LrclibFetcher(NamProvider namProvider, QObject* parent)
    : QObject(parent), namProvider_(std::move(namProvider)) {}

QNetworkAccessManager* LrclibFetcher::ensureNam() {
    if (namProvider_) {
        return namProvider_();
    }
    if (ownedNam_ == nullptr) {
        ownedNam_ = new QNetworkAccessManager(this);
    }
    return ownedNam_;
}

void LrclibFetcher::fetch(const LyricsRequest& req, Callback done) {
    if (req.title.empty()) {
        done(LyricsResult{}, {});
        return;
    }

    QUrl url(QStringLiteral("https://lrclib.net/api/get"));
    QUrlQuery query;
    query.addQueryItem(QStringLiteral("track_name"), QString::fromStdString(req.title));
    if (!req.artist.empty()) {
        query.addQueryItem(QStringLiteral("artist_name"), QString::fromStdString(req.artist));
    }
    if (!req.album.empty()) {
        query.addQueryItem(QStringLiteral("album_name"), QString::fromStdString(req.album));
    }
    if (req.durationSec > 0) {
        query.addQueryItem(QStringLiteral("duration"), QString::number(req.durationSec));
    }
    url.setQuery(query);

    QNetworkRequest netReq(url);
    netReq.setHeader(QNetworkRequest::UserAgentHeader,
                     QStringLiteral("DuxShell/1 (+https://github.com/duxlabs-dev/dux-shell)"));
    netReq.setTransferTimeout(6000);

    QNetworkReply* reply = ensureNam()->get(netReq);
    QObject::connect(reply, &QNetworkReply::finished, this, [reply, cb = std::move(done)]() mutable {
        const QByteArray body = reply->readAll();
        const int httpStatus = reply->attribute(QNetworkRequest::HttpStatusCodeAttribute).toInt();
        const QNetworkReply::NetworkError netErr = reply->error();
        const QString errStr = reply->errorString();
        reply->deleteLater();

        if (httpStatus == 404) {
            cb(LyricsResult{}, {});
            return;
        }
        if (netErr != QNetworkReply::NoError && body.isEmpty()) {
            cb(LyricsResult{}, errStr.toStdString());
            return;
        }

        auto doc = ipc::JsonDoc::parse(std::string(body.constData(), static_cast<size_t>(body.size())));
        if (!doc.valid() || !yyjson_is_obj(doc.root())) {
            cb(LyricsResult{}, {});
            return;
        }

        LyricsResult res;
        res.source = "lrclib";
        res.attribution.name = "LRCLIB";
        res.attribution.url = "https://lrclib.net";
        res.instrumental = ipc::json::getBool(doc.root(), "instrumental").value_or(false);
        const std::string syncedText(ipc::json::getStr(doc.root(), "syncedLyrics").value_or(""));
        res.plain = std::string(ipc::json::getStr(doc.root(), "plainLyrics").value_or(""));
        if (!syncedText.empty()) {
            res.synced = LyricsManager::parseLrc(syncedText);
        }
        res.found = res.instrumental || !res.synced.empty() || !res.plain.empty();
        cb(std::move(res), {});
    });
}

LyricsManager::LyricsManager(
    std::string cacheDir, std::unique_ptr<ILyricsFetcher> fetcher, QObject* parent)
    : QObject(parent),
      cacheDir_(cacheDir.empty() ? resolveDefaultCacheDir() : std::move(cacheDir)),
      fetcher_(std::move(fetcher)) {}

std::vector<LyricLine> LyricsManager::parseLrc(std::string_view lrcText) {
    std::vector<LyricLine> out;
    while (!lrcText.empty()) {
        const size_t nl = lrcText.find('\n');
        std::string_view line = (nl == std::string_view::npos) ? lrcText : lrcText.substr(0, nl);
        lrcText = (nl == std::string_view::npos) ? std::string_view{} : lrcText.substr(nl + 1);

        if (!line.empty() && line.back() == '\r') {
            line.remove_suffix(1);
        }

        std::vector<double> stamps;
        while (line.starts_with('[')) {
            const size_t close = line.find(']');
            if (close == std::string_view::npos) {
                break;
            }
            const std::string_view inside = line.substr(1, close - 1);
            if (auto ts = parseTimestampTag(inside)) {
                stamps.push_back(*ts);
            }
            line.remove_prefix(close + 1);
        }
        if (stamps.empty()) {
            continue;
        }
        while (!line.empty() && (line.front() == ' ' || line.front() == '\t')) {
            line.remove_prefix(1);
        }
        for (double ts : stamps) {
            out.push_back(LyricLine{.t = ts, .e = 0.0, .x = std::string(line)});
        }
    }
    std::stable_sort(out.begin(), out.end(), [](const LyricLine& a, const LyricLine& b) { return a.t < b.t; });
    return out;
}

std::string LyricsManager::cacheKeyFor(const LyricsRequest& req) {
    const std::string payload = toLowerTrim(req.artist) + "\n" + toLowerTrim(req.title) + "\n" +
                                toLowerTrim(req.album) + "\n" + std::to_string(req.durationSec);
    const QByteArray digest =
        QCryptographicHash::hash(QByteArray::fromStdString(payload), QCryptographicHash::Sha256).toHex();
    return digest.toStdString();
}

std::string LyricsManager::cacheFilePath(const std::string& key) const {
    return cacheDir_ + "/" + key + ".json";
}

std::optional<LyricsResult> LyricsManager::lookupCached(const LyricsRequest& req) const {
    if (const std::string lrcPath = sidecarPathForUrl(req.fileUrl); !lrcPath.empty()) {
        std::error_code ec;
        if (fs::exists(lrcPath, ec) && fs::is_regular_file(lrcPath, ec)) {
            const std::string rawLrc = readFileString(lrcPath);
            auto parsed = parseLrc(rawLrc);
            if (!parsed.empty()) {
                LyricsResult res;
                res.found = true;
                res.source = "local";
                res.synced = std::move(parsed);
                res.attribution.name = "Local .lrc";
                return res;
            }
        }
    }

    const std::string raw = readFileString(cacheFilePath(cacheKeyFor(req)));
    if (raw.empty()) {
        return std::nullopt;
    }
    return deserializeLyricsJson(raw);
}

bool LyricsManager::storeCached(const LyricsRequest& req, const LyricsResult& result) const {
    if (!result.found) {
        return false;
    }
    std::error_code ec;
    fs::create_directories(cacheDir_, ec);
    if (ec) {
        return false;
    }
    ipc::JsonMutDoc doc;
    yyjson_mut_val* root = doc.setRootObj();
    serializeLyricsResult(doc, root, result);

    QSaveFile save(QString::fromStdString(cacheFilePath(cacheKeyFor(req))));
    if (!save.open(QIODevice::WriteOnly | QIODevice::Text)) {
        return false;
    }
    const std::string out = doc.toNdjson();
    save.write(out.data(), static_cast<qint64>(out.size()));
    return save.commit();
}

void LyricsManager::lookup(const LyricsRequest& req, std::function<void(LyricsResult, std::string)> done) {
    if (auto cached = lookupCached(req); cached.has_value() && cached->found) {
        done(std::move(*cached), {});
        return;
    }
    if (!req.allowNetwork || fetcher_ == nullptr || req.title.empty()) {
        done(LyricsResult{}, {});
        return;
    }
    fetcher_->fetch(req, [this, req, cb = std::move(done)](LyricsResult res, std::string err) mutable {
        if (err.empty() && res.found) {
            storeCached(req, res);
        }
        cb(std::move(res), std::move(err));
    });
}

void LyricsManager::registerIpc(ipc::IpcServer& server) {
    server.addCapability("lyrics");
    server.router().handlePrefix("lyrics.", [this, &server](ipc::ConnWriter& conn, const ipc::Request& req) {
        if (req.method != "lyrics.get") {
            conn.respondError(req.id, "unknown method: " + std::string(req.method));
            return;
        }
        LyricsRequest lr;
        lr.title = std::string(ipc::json::getStr(req.params, "title").value_or(""));
        lr.artist = std::string(ipc::json::getStr(req.params, "artist").value_or(""));
        lr.album = std::string(ipc::json::getStr(req.params, "album").value_or(""));
        lr.durationSec = ipc::json::getInt(req.params, "duration").value_or(0);
        lr.fileUrl = std::string(ipc::json::getStr(req.params, "fileUrl").value_or(""));
        lr.allowNetwork = ipc::json::getBool(req.params, "allowNetwork").value_or(false);
        if (req.params != nullptr) {
            if (yyjson_val* provs = yyjson_obj_get(req.params, "providers"); provs && yyjson_is_arr(provs)) {
                size_t idx = 0, max = 0;
                yyjson_val* item = nullptr;
                yyjson_arr_foreach(provs, idx, max, item) {
                    if (yyjson_is_str(item)) {
                        lr.providers.emplace_back(yyjson_get_str(item), yyjson_get_len(item));
                    }
                }
            }
        }

        const uint64_t connId = conn.connectionId();
        const ipc::RequestId rid = req.id;
        lookup(lr, [&server, connId, rid](LyricsResult res, std::string err) {
            if (!err.empty()) {
                server.respondAsyncError(connId, rid, err);
                return;
            }
            server.respondAsync(connId, rid, [&res](ipc::JsonMutDoc& doc) {
                yyjson_mut_val* obj = doc.newObj();
                serializeLyricsResult(doc, obj, res);
                return obj;
            });
        });
    });
}

}  // namespace dms::lyrics
