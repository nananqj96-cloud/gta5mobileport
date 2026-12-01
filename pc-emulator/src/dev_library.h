#pragma once

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#endif

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <iomanip>
#include <string>
#include <vector>

namespace vicebox {
// User-owned entries only. EXEs are native programs, not sandboxed content.
struct DevGame {
    std::string name;
    int kind = 0; // 0: URL, 1: HTML source, 2: Windows executable
    std::string content;
    bool enabled = true;
};

inline bool SaveDevLibrary(const std::filesystem::path& path, const std::vector<DevGame>& games) {
    auto tmp = path; tmp += L".tmp";
    std::ofstream out(tmp, std::ios::binary | std::ios::trunc);
    if (!out) return false;
    out << "AETHERIX_DEV_1\n" << games.size() << '\n';
    for (const auto& game : games)
        out << game.kind << ' ' << game.enabled << ' ' << std::quoted(game.name) << ' '
            << std::quoted(game.content) << '\n';
    out.close();
    if (!out) return false;
    std::error_code ec;
    // Windows rename cannot replace an existing file. Keep the old data on failure.
#ifdef _WIN32
    if (!MoveFileExW(tmp.c_str(), path.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) return false;
#else
    std::filesystem::rename(tmp, path, ec);
    if (ec) return false;
#endif
    return true;
}

inline std::vector<DevGame> LoadDevLibrary(const std::filesystem::path& path) {
    std::vector<DevGame> games;
    std::ifstream in(path, std::ios::binary);
    std::string version;
    size_t count = 0;
    if (!(in >> version >> count) || version != "AETHERIX_DEV_1" || count > 256) return games;
    for (size_t i = 0; i < count; ++i) {
        DevGame g;
        if (!(in >> g.kind >> g.enabled >> std::quoted(g.name) >> std::quoted(g.content)) ||
            g.kind < 0 || g.kind > 2 || g.name.size() > 127 || g.content.size() > 65535) return {};
        games.push_back(std::move(g));
    }
    return games;
}

inline std::string FileUrlFromUtf8Path(std::string path) {
    std::replace(path.begin(), path.end(), '\\', '/');
    static const char* hex = "0123456789ABCDEF";
    std::string url = "file:///";
    for (unsigned char c : path) {
        if ((c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') ||
            (c >= '0' && c <= '9') || c == '/' || c == ':' || c == '-' || c == '_' || c == '.' || c == '~')
            url += static_cast<char>(c);
        else { url += '%'; url += hex[c >> 4]; url += hex[c & 15]; }
    }
    return url;
}
} // namespace vicebox
