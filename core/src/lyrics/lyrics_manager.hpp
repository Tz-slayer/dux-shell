#pragma once

#include "ipc/ipc_server.hpp"

#include <QNetworkAccessManager>
#include <QObject>

#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

namespace dms::lyrics {

struct LyricLine {
    double t = 0.0;  // start time in seconds
    double e = 0.0;  // optional end time in seconds
    std::string x;   // lyric text
};

struct Attribution {
    std::string name;
    std::string url;
    std::string text;
};

struct LyricsRequest {
    std::string title;
    std::string artist;
    std::string album;
    int64_t durationSec = 0;
    std::string fileUrl;
    bool allowNetwork = false;
    std::vector<std::string> providers;
};

struct LyricsResult {
    bool found = false;
    bool instrumental = false;
    std::string source;
    std::vector<LyricLine> synced;
    std::string plain;
    Attribution attribution;
};

class ILyricsFetcher {
public:
    using Callback = std::function<void(LyricsResult, std::string err)>;
    virtual ~ILyricsFetcher() = default;
    virtual void fetch(const LyricsRequest& req, Callback done) = 0;
};

/// Async LRCLIB HTTP fetcher using lazy shared QNetworkAccessManager (zero polling).
class LrclibFetcher final : public QObject, public ILyricsFetcher {
    Q_OBJECT

public:
    using NamProvider = std::function<QNetworkAccessManager*()>;
    explicit LrclibFetcher(NamProvider namProvider = nullptr, QObject* parent = nullptr);
    void fetch(const LyricsRequest& req, Callback done) override;

private:
    QNetworkAccessManager* ensureNam();
    NamProvider namProvider_;
    QNetworkAccessManager* ownedNam_ = nullptr;
};

/// Manages LRC parsing, local .lrc sidecar & JSON disk cache, and async lyrics lookup.
class LyricsManager : public QObject {
    Q_OBJECT

public:
    explicit LyricsManager(
        std::string cacheDir = {},
        std::unique_ptr<ILyricsFetcher> fetcher = nullptr,
        QObject* parent = nullptr);

    [[nodiscard]] static std::vector<LyricLine> parseLrc(std::string_view lrcText);
    [[nodiscard]] static std::string cacheKeyFor(const LyricsRequest& req);

    /// Synchronous cache / sidecar lookup; returns std::nullopt on miss.
    [[nodiscard]] std::optional<LyricsResult> lookupCached(const LyricsRequest& req) const;
    bool storeCached(const LyricsRequest& req, const LyricsResult& result) const;

    void lookup(const LyricsRequest& req, std::function<void(LyricsResult, std::string)> done);
    void registerIpc(ipc::IpcServer& server);

private:
    [[nodiscard]] std::string cacheFilePath(const std::string& key) const;

    std::string cacheDir_;
    std::unique_ptr<ILyricsFetcher> fetcher_;
};

}  // namespace dms::lyrics
