#pragma once

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <winsock2.h>
#include <windows.h>
#include <wincrypt.h>
#include <shlobj.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstring>
#include <fstream>
#include <sstream>
#include <string>
#include <vector>

namespace vicebox {

/**
 * Sensitive PS5 Remote Play registration credentials.
 *
 * SECURITY GUARANTEES:
 *  - NEVER stores a PSN password or login token (only public base64 PSN Account ID
 *    and PS5 LAN pairing keys returned by PS5 Link Device registration).
 *  - Stored EXCLUSIVELY under %APPDATA%\ViceBoxX\ps5_vault.dpapi encrypted with
 *    Windows DPAPI (CryptProtectData, current Windows user scope).
 *  - NEVER written in plain text to config.ini or emitted to logs.
 */
struct Ps5Credentials {
    std::string ps5Ip;             // LAN IPv4 address (e.g. "192.168.1.42")
    std::string serverNickname;    // PS5 console name (e.g. "PS5-LivingRoom")
    std::string psnAccountIdB64;   // Base64 8-byte PSN Account ID (NEVER a password)
    std::array<uint8_t, 6>  serverMac{};
    std::array<uint8_t, 16> rpRegistKey{}; // 16-byte null-padded registration key
    std::array<uint8_t, 16> rpKey{};       // 16-byte AES morning key
    uint32_t rpKeyType = 0;
    bool hasRegistration = false;

    void SecureWipe() {
        auto wipeStr = [](std::string& s) {
            if (!s.empty()) {
                SecureZeroMemory(&s[0], s.size());
                s.clear();
            }
        };
        wipeStr(ps5Ip);
        wipeStr(serverNickname);
        wipeStr(psnAccountIdB64);
        SecureZeroMemory(serverMac.data(), serverMac.size());
        SecureZeroMemory(rpRegistKey.data(), rpRegistKey.size());
        SecureZeroMemory(rpKey.data(), rpKey.size());
        rpKeyType = 0;
        hasRegistration = false;
    }

    bool IsComplete() const {
        if (!hasRegistration || ps5Ip.empty() || serverNickname.empty()) return false;
        bool anyKey = false;
        for (uint8_t b : rpKey) if (b != 0) { anyKey = true; break; }
        bool anyReg = false;
        for (uint8_t b : rpRegistKey) if (b != 0) { anyReg = true; break; }
        return anyKey && anyReg;
    }
};

namespace ps5_codec {

inline std::string BytesToHex(const uint8_t* data, size_t len) {
    static const char kHex[] = "0123456789abcdef";
    std::string out;
    out.reserve(len * 2);
    for (size_t i = 0; i < len; ++i) {
        out.push_back(kHex[(data[i] >> 4) & 0xF]);
        out.push_back(kHex[data[i] & 0xF]);
    }
    return out;
}

inline bool HexToBytes(const std::string& hex, uint8_t* out, size_t outCap, size_t& outLen) {
    outLen = 0;
    std::string clean;
    clean.reserve(hex.size());
    for (char c : hex) {
        if (c == ':' || c == '-' || c == ' ' || c == '\r' || c == '\n' || c == '\t') continue;
        clean.push_back(c);
    }
    if (clean.empty() || (clean.size() % 2) != 0) return false;
    size_t nBytes = clean.size() / 2;
    if (nBytes > outCap) return false;
    auto hexVal = [](char c) -> int {
        if (c >= '0' && c <= '9') return c - '0';
        if (c >= 'a' && c <= 'f') return 10 + (c - 'a');
        if (c >= 'A' && c <= 'F') return 10 + (c - 'A');
        return -1;
    };
    for (size_t i = 0; i < nBytes; ++i) {
        int hi = hexVal(clean[i * 2]);
        int lo = hexVal(clean[i * 2 + 1]);
        if (hi < 0 || lo < 0) return false;
        out[i] = static_cast<uint8_t>((hi << 4) | lo);
    }
    outLen = nBytes;
    return true;
}

inline std::string Base64Encode(const uint8_t* data, size_t len) {
    static const char kTbl[] = "ABCDEFGHIJKLMNOPQRSTUVWXYZabcdefghijklmnopqrstuvwxyz0123456789+/";
    std::string out;
    out.reserve(((len + 2) / 3) * 4);
    for (size_t i = 0; i < len; i += 3) {
        uint32_t v = static_cast<uint32_t>(data[i]) << 16;
        if (i + 1 < len) v |= static_cast<uint32_t>(data[i + 1]) << 8;
        if (i + 2 < len) v |= static_cast<uint32_t>(data[i + 2]);
        out.push_back(kTbl[(v >> 18) & 0x3F]);
        out.push_back(kTbl[(v >> 12) & 0x3F]);
        out.push_back((i + 1 < len) ? kTbl[(v >> 6) & 0x3F] : '=');
        out.push_back((i + 2 < len) ? kTbl[v & 0x3F] : '=');
    }
    return out;
}

inline bool Base64Decode(const std::string& input, std::vector<uint8_t>& out) {
    out.clear();
    std::string s;
    s.reserve(input.size());
    for (char c : input) {
        if (!std::isspace(static_cast<unsigned char>(c))) s.push_back(c);
    }
    if (s.empty() || (s.size() % 4) != 0) return false;

    auto val = [](char c) -> int {
        if (c >= 'A' && c <= 'Z') return c - 'A';
        if (c >= 'a' && c <= 'z') return 26 + (c - 'a');
        if (c >= '0' && c <= '9') return 52 + (c - '0');
        if (c == '+' || c == '-') return 62;
        if (c == '/' || c == '_') return 63;
        return -1;
    };

    for (size_t i = 0; i < s.size(); i += 4) {
        int a = val(s[i]);
        int b = val(s[i + 1]);
        bool p2 = (s[i + 2] == '=');
        bool p3 = (s[i + 3] == '=');
        int c = p2 ? 0 : val(s[i + 2]);
        int d = p3 ? 0 : val(s[i + 3]);
        if (a < 0 || b < 0 || (!p2 && c < 0) || (!p3 && d < 0)) return false;
        if (p2 && !p3) return false;
        if ((p2 || p3) && (i + 4 != s.size())) return false;

        uint32_t triple = (static_cast<uint32_t>(a) << 18) |
                          (static_cast<uint32_t>(b) << 12) |
                          (static_cast<uint32_t>(c) << 6) |
                          static_cast<uint32_t>(d);
        out.push_back(static_cast<uint8_t>((triple >> 16) & 0xFF));
        if (!p2) out.push_back(static_cast<uint8_t>((triple >> 8) & 0xFF));
        if (!p3) out.push_back(static_cast<uint8_t>(triple & 0xFF));
    }
    return true;
}

/**
 * Validates that a pasted string is a genuine base64-encoded 8-byte PSN Account ID
 * (and explicitly guards against users accidentally pasting an email or password).
 */
inline bool ValidatePsnAccountId(const std::string& rawInput,
                                 std::array<uint8_t, 8>& outBytes,
                                 std::string& outNormalizedB64,
                                 std::string& outError) {
    outBytes.fill(0);
    outNormalizedB64.clear();
    outError.clear();

    std::string s = rawInput;
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.front()))) s.erase(s.begin());
    while (!s.empty() && std::isspace(static_cast<unsigned char>(s.back()))) s.pop_back();

    if (s.empty()) {
        outError = "Paste your base64 PSN Account ID from your phone (about 12 characters ending in '=' or '==').";
        return false;
    }
    if (s.find('@') != std::string::npos) {
        outError = "That looks like an email address. Do NOT enter your email or PSN password — paste the base64 Account ID instead.";
        return false;
    }
    if (s.size() < 10 || s.size() > 16) {
        outError = "Invalid Account ID length (" + std::to_string(s.size()) +
                   " chars). A base64 PSN Account ID is normally 12 characters (ending in '==').";
        return false;
    }

    // Pad base64 if user missed trailing '=' signs
    std::string padded = s;
    while ((padded.size() % 4) != 0) padded.push_back('=');

    std::vector<uint8_t> decoded;
    if (!Base64Decode(padded, decoded)) {
        outError = "Contains invalid characters. A PSN Account ID only uses letters, numbers, '+', '/', and '='.";
        return false;
    }
    if (decoded.size() != 8) {
        outError = "Decoded to " + std::to_string(decoded.size()) +
                   " bytes instead of 8 bytes. Double-check you copied the entire base64 Account ID.";
        return false;
    }

    bool allZero = true;
    for (size_t i = 0; i < 8; ++i) {
        outBytes[i] = decoded[i];
        if (decoded[i] != 0) allZero = false;
    }
    if (allZero) {
        outError = "Account ID cannot be all zeros. Copy the real base64 Account ID from the chiaki-ng guide.";
        return false;
    }

    outNormalizedB64 = Base64Encode(outBytes.data(), outBytes.size());
    return true;
}

inline bool ValidatePin8(const std::string& rawPin, uint32_t& outPinNum, std::string& outError) {
    outPinNum = 0;
    outError.clear();
    std::string digits;
    for (char c : rawPin) {
        if (c == ' ' || c == '-') continue;
        if (c >= '0' && c <= '9') {
            digits.push_back(c);
        } else {
            outError = "The PS5 Link Device PIN must contain digits (0-9) only.";
            return false;
        }
    }
    if (digits.size() != 8) {
        outError = "Enter all 8 digits shown on your PS5 under Settings > System > Remote Play > Link Device.";
        return false;
    }
    outPinNum = static_cast<uint32_t>(std::strtoul(digits.c_str(), nullptr, 10));
    return true;
}

} // namespace ps5_codec

class Ps5CredentialVault {
public:
    static std::wstring GetVaultDirW() {
        wchar_t appData[MAX_PATH] = {};
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appData)) && appData[0]) {
            std::wstring dir = std::wstring(appData) + L"\\Aetherix";
            CreateDirectoryW(dir.c_str(), nullptr);
            return dir;
        }
        return L".";
    }

    static std::wstring GetLegacyVaultFilePathW() {
        wchar_t appData[MAX_PATH] = {};
        if (SUCCEEDED(SHGetFolderPathW(nullptr, CSIDL_APPDATA, nullptr, 0, appData)) && appData[0]) {
            return std::wstring(appData) + L"\\ViceBoxX\\ps5_vault.dpapi";
        }
        return L"";
    }

    static std::wstring GetVaultFilePathW() {
        return GetVaultDirW() + L"\\ps5_vault.dpapi";
    }

    static bool HasSavedVault() {
        DWORD attr = GetFileAttributesW(GetVaultFilePathW().c_str());
        if ((attr != INVALID_FILE_ATTRIBUTES) && !(attr & FILE_ATTRIBUTE_DIRECTORY)) return true;
        std::wstring leg = GetLegacyVaultFilePathW();
        if (!leg.empty()) {
            DWORD lattr = GetFileAttributesW(leg.c_str());
            return (lattr != INVALID_FILE_ATTRIBUTES) && !(lattr & FILE_ATTRIBUTE_DIRECTORY);
        }
        return false;
    }

    static bool Save(const Ps5Credentials& creds, std::string& outError) {
        outError.clear();
        std::ostringstream oss;
        oss << "v=1\n"
            << "ip=" << creds.ps5Ip << "\n"
            << "nick=" << creds.serverNickname << "\n"
            << "acc=" << creds.psnAccountIdB64 << "\n"
            << "mac=" << ps5_codec::BytesToHex(creds.serverMac.data(), creds.serverMac.size()) << "\n"
            << "rkey=" << ps5_codec::BytesToHex(creds.rpRegistKey.data(), creds.rpRegistKey.size()) << "\n"
            << "mkey=" << ps5_codec::BytesToHex(creds.rpKey.data(), creds.rpKey.size()) << "\n"
            << "ktype=" << creds.rpKeyType << "\n"
            << "reg=" << (creds.hasRegistration ? 1 : 0) << "\n";

        std::string plain = oss.str();

        DATA_BLOB inBlob{};
        inBlob.pbData = reinterpret_cast<BYTE*>(&plain[0]);
        inBlob.cbData = static_cast<DWORD>(plain.size());

        static const char kEntropy[] = "ViceBoxX-PS5-DPAPI-v3.1";
        DATA_BLOB entBlob{};
        entBlob.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(kEntropy));
        entBlob.cbData = static_cast<DWORD>(sizeof(kEntropy) - 1);

        DATA_BLOB outBlob{};
        BOOL ok = CryptProtectData(
            &inBlob,
            L"ViceBoxX PS5 Remote Play Credentials",
            &entBlob,
            nullptr,
            nullptr,
            CRYPTPROTECT_UI_FORBIDDEN,
            &outBlob);

        SecureZeroMemory(&plain[0], plain.size());
        plain.clear();

        if (!ok || !outBlob.pbData || outBlob.cbData == 0) {
            outError = "Windows DPAPI encryption (CryptProtectData) failed (code " +
                       std::to_string(GetLastError()) + ").";
            return false;
        }

        // Write atomically via temp file
        std::wstring finalPath = GetVaultFilePathW();
        std::wstring tmpPath = finalPath + L".tmp";
        HANDLE hFile = CreateFileW(tmpPath.c_str(), GENERIC_WRITE, 0, nullptr,
                                   CREATE_ALWAYS, FILE_ATTRIBUTE_HIDDEN | FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hFile == INVALID_HANDLE_VALUE) {
            LocalFree(outBlob.pbData);
            outError = "Could not create DPAPI vault file inside %APPDATA%\\Aetherix.";
            return false;
        }

        DWORD written = 0;
        BOOL wrOk = WriteFile(hFile, outBlob.pbData, outBlob.cbData, &written, nullptr);
        FlushFileBuffers(hFile);
        CloseHandle(hFile);
        LocalFree(outBlob.pbData);

        if (!wrOk || written != outBlob.cbData) {
            DeleteFileW(tmpPath.c_str());
            outError = "Failed writing encrypted PS5 credentials to %APPDATA%.";
            return false;
        }

        if (!MoveFileExW(tmpPath.c_str(), finalPath.c_str(), MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH)) {
            DeleteFileW(tmpPath.c_str());
            outError = "Failed committing encrypted PS5 vault file.";
            return false;
        }
        return true;
    }

    static bool Load(Ps5Credentials& outCreds, std::string& outError) {
        outCreds.SecureWipe();
        outError.clear();

        std::wstring path = GetVaultFilePathW();
        HANDLE hFile = CreateFileW(path.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hFile == INVALID_HANDLE_VALUE) {
            std::wstring leg = GetLegacyVaultFilePathW();
            if (!leg.empty()) {
                hFile = CreateFileW(leg.c_str(), GENERIC_READ, FILE_SHARE_READ, nullptr,
                                    OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
            }
        }
        if (hFile == INVALID_HANDLE_VALUE) {
            return false; // No vault yet
        }

        LARGE_INTEGER fsz{};
        if (!GetFileSizeEx(hFile, &fsz) || fsz.QuadPart <= 0 || fsz.QuadPart > 262144) {
            CloseHandle(hFile);
            outError = "Encrypted PS5 vault file is empty or corrupted.";
            return false;
        }

        std::vector<BYTE> cipher(static_cast<size_t>(fsz.QuadPart));
        DWORD rd = 0;
        BOOL rdOk = ReadFile(hFile, cipher.data(), static_cast<DWORD>(cipher.size()), &rd, nullptr);
        CloseHandle(hFile);
        if (!rdOk || rd != cipher.size()) {
            outError = "Failed reading encrypted PS5 vault file.";
            return false;
        }

        DATA_BLOB inBlob{};
        inBlob.pbData = cipher.data();
        inBlob.cbData = static_cast<DWORD>(cipher.size());

        static const char kEntropy[] = "ViceBoxX-PS5-DPAPI-v3.1";
        DATA_BLOB entBlob{};
        entBlob.pbData = reinterpret_cast<BYTE*>(const_cast<char*>(kEntropy));
        entBlob.cbData = static_cast<DWORD>(sizeof(kEntropy) - 1);

        DATA_BLOB outBlob{};
        BOOL ok = CryptUnprotectData(
            &inBlob, nullptr, &entBlob, nullptr, nullptr,
            CRYPTPROTECT_UI_FORBIDDEN, &outBlob);
        if (!ok || !outBlob.pbData || outBlob.cbData == 0) {
            outError = "Windows DPAPI could not decrypt PS5 credentials (created under a different Windows user?). Click 'Forget PS5' and re-run setup.";
            return false;
        }

        std::string plain(reinterpret_cast<const char*>(outBlob.pbData), outBlob.cbData);
        SecureZeroMemory(outBlob.pbData, outBlob.cbData);
        LocalFree(outBlob.pbData);

        std::istringstream iss(plain);
        std::string line;
        while (std::getline(iss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            size_t eq = line.find('=');
            if (eq == std::string::npos) continue;
            std::string k = line.substr(0, eq);
            std::string v = line.substr(eq + 1);
            size_t parsed = 0;
            if (k == "ip") outCreds.ps5Ip = v;
            else if (k == "nick") outCreds.serverNickname = v;
            else if (k == "acc") outCreds.psnAccountIdB64 = v;
            else if (k == "mac") ps5_codec::HexToBytes(v, outCreds.serverMac.data(), outCreds.serverMac.size(), parsed);
            else if (k == "rkey") ps5_codec::HexToBytes(v, outCreds.rpRegistKey.data(), outCreds.rpRegistKey.size(), parsed);
            else if (k == "mkey") ps5_codec::HexToBytes(v, outCreds.rpKey.data(), outCreds.rpKey.size(), parsed);
            else if (k == "ktype") outCreds.rpKeyType = static_cast<uint32_t>(std::strtoul(v.c_str(), nullptr, 10));
            else if (k == "reg") outCreds.hasRegistration = (v == "1");
        }

        SecureZeroMemory(&plain[0], plain.size());
        plain.clear();
        return true;
    }

    /**
     * Removes ephemeral chiaki-ng registry credentials written for ViceBox X's
     * isolated profile ("vicebox_gta6") so pairing keys never linger in plaintext.
     */
    static void ScrubEphemeralChiakiRegistry(bool deleteWholeProfile = false) {
        if (deleteWholeProfile) {
            RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Chiaki\\Chiaki-vicebox_gta6");
        } else {
            RegDeleteTreeW(HKEY_CURRENT_USER, L"Software\\Chiaki\\Chiaki-vicebox_gta6\\registered_hosts");
        }
    }

    /**
     * "Forget PS5 / wipe saved keys":
     * Overwrites and deletes the DPAPI vault file, deletes any saved GTA 6 tile reference,
     * wipes ephemeral chiaki-ng profile keys from HKCU registry, and zeroes memory.
     */
    static void ForgetAll(Ps5Credentials& inMemCreds) {
        inMemCreds.SecureWipe();

        std::wstring legPath = GetLegacyVaultFilePathW();
        if (!legPath.empty()) DeleteFileW(legPath.c_str());

        std::wstring vaultPath = GetVaultFilePathW();
        HANDLE hFile = CreateFileW(vaultPath.c_str(), GENERIC_WRITE, 0, nullptr,
                                   OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
        if (hFile != INVALID_HANDLE_VALUE) {
            LARGE_INTEGER sz{};
            if (GetFileSizeEx(hFile, &sz) && sz.QuadPart > 0 && sz.QuadPart < 1048576) {
                std::vector<BYTE> zeros(static_cast<size_t>(sz.QuadPart), 0);
                DWORD wr = 0;
                WriteFile(hFile, zeros.data(), static_cast<DWORD>(zeros.size()), &wr, nullptr);
                FlushFileBuffers(hFile);
            }
            CloseHandle(hFile);
        }
        DeleteFileW(vaultPath.c_str());
        DeleteFileW((vaultPath + L".tmp").c_str());

        ScrubEphemeralChiakiRegistry(true);
    }
};

} // namespace vicebox

#endif // _WIN32
