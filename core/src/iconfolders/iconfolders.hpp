#pragma once

#include <optional>
#include <string>
#include <vector>

namespace dms::iconfolders {

struct Options {
    std::string stateDir;
    std::string iconTheme;
    std::string mode = "dark";
    std::string appStyle = "color";
    std::string shape;
    bool gradient = false;
    std::string tileColor = "theme";
    std::string colorSource = "score";
    std::string tileStyle = "tonal";
    int tileTone = -1;
    int ownTone = -1;
    std::string fileStyle = "standard";
    bool noHighlight = false;
    std::string ownTile = "theme";
    bool noInitials = false;
    bool shadow = false;
    int finishStrength = -1;
};

struct ThemeInfo {
    std::string name;
    bool removable = false;
    std::vector<std::string> icons;
};

struct CursorInfo {
    std::string name;
    bool removable = false;
    std::string pointer;
    std::vector<std::string> cursors;
    std::vector<int> sizes;
};

struct LibraryError {
    std::string code;
    std::vector<std::string> themes;
    std::string reason;
};

struct ProbeResult {
    bool supported = false;
    std::string code;
    std::string reason;
};

struct ApplyState {
    std::string base;
    std::string applied;
    std::string inputs;
    std::string dir;
    std::vector<std::pair<std::string, std::string>> icons;
    bool bare = false;
    std::string key;
};

std::string defaultIconsDir();
std::vector<std::string> defaultBaseDirs();

bool validateAppStyle(const std::string& style, std::string& errOut);
bool validateFileStyle(const std::string& style, std::string& errOut);

std::vector<ThemeInfo> listThemes(const Options& opts);
std::vector<CursorInfo> listCursors(const Options& opts);

bool installTheme(const Options& opts, const std::string& source, bool replace,
                  std::vector<std::string>& installedOut, LibraryError& errOut);
bool removeTheme(const Options& opts, const std::string& name, const std::vector<std::string>& inUse,
                 LibraryError& errOut);
bool installCursor(const Options& opts, const std::string& source, bool replace,
                   std::vector<std::string>& installedOut, LibraryError& errOut);
bool removeCursor(const Options& opts, const std::string& name, const std::vector<std::string>& inUse,
                  LibraryError& errOut);

ProbeResult probeTheme(const Options& opts);
bool runIconFolders(const Options& opts, bool clearAll, ApplyState& stateOut, std::string& errOut);

std::string serializeLibraryJson(const std::vector<ThemeInfo>& themes, const std::vector<CursorInfo>& cursors);
std::string serializeThemesResultJson(const std::vector<std::string>& themes);
std::string serializeLibraryErrorJson(const LibraryError& err);
std::string serializeProbeJson(const ProbeResult& p);
std::string serializeApplyStateJson(const ApplyState& st);

}  // namespace dms::iconfolders
