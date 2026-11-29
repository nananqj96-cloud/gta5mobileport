#pragma once

#ifdef _WIN32

#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#ifndef NOMINMAX
#define NOMINMAX
#endif

#include <winsock2.h>
#include <ws2tcpip.h>
#include <windows.h>
#include <bcrypt.h>
#include <iphlpapi.h>

#include <algorithm>
#include <array>
#include <cctype>
#include <cstdint>
#include <cstdio>
#include <cstdlib>
#include <cstring>
#include <sstream>
#include <string>
#include <vector>

#include "ps5_vault.h"

namespace vicebox {

enum class Ps5PowerState {
    Offline = 0,
    Ready   = 1, // HTTP 200 Ok (PS5 is awake)
    Standby = 2  // HTTP 620 Server Standby (PS5 is in Rest Mode)
};

struct Ps5DiscoveredHost {
    std::string ip;
    std::string hostName;
    std::string hostId;
    std::string hostType;       // e.g. "PS5"
    std::string systemVersion;
    std::string runningAppName;
    std::string runningAppTitleId;
    Ps5PowerState state = Ps5PowerState::Offline;
    double rttMs = 0.0;
};

namespace ps5_proto {

static constexpr uint16_t kDiscoveryPortPs5 = 9302;
static constexpr uint16_t kRegistPort       = 9295;
static constexpr const char* kDiscoveryVersionPs5 = "00030010";

inline std::string TrimAscii(const std::string& s) {
    size_t a = 0;
    while (a < s.size() && std::isspace(static_cast<unsigned char>(s[a]))) ++a;
    size_t b = s.size();
    while (b > a && std::isspace(static_cast<unsigned char>(s[b - 1]))) --b;
    return s.substr(a, b - a);
}

inline std::string ToLowerAsciiStr(std::string s) {
    for (char& c : s) c = static_cast<char>(std::tolower(static_cast<unsigned char>(c)));
    return s;
}

inline bool IsValidIpv4(const std::string& ip) {
    in_addr addr{};
    return inet_pton(AF_INET, ip.c_str(), &addr) == 1;
}

inline std::vector<uint32_t> CollectLanBroadcastAddrs() {
    std::vector<uint32_t> out;
    ULONG sz = 0;
    if (GetIpAddrTable(nullptr, &sz, FALSE) == ERROR_INSUFFICIENT_BUFFER && sz > 0) {
        std::vector<BYTE> buf(sz);
        auto* tbl = reinterpret_cast<MIB_IPADDRTABLE*>(buf.data());
        if (GetIpAddrTable(tbl, &sz, FALSE) == NO_ERROR) {
            for (DWORD i = 0; i < tbl->dwNumEntries; ++i) {
                DWORD ip = tbl->table[i].dwAddr;
                DWORD mask = tbl->table[i].dwMask;
                if (ip == 0 || mask == 0) continue;
                // Skip 127.x.x.x loopback
                if ((ip & 0xFF) == 127) continue;
                uint32_t bcast = ip | (~mask);
                if (std::find(out.begin(), out.end(), bcast) == out.end()) {
                    out.push_back(bcast);
                }
            }
        }
    }
    uint32_t globalBcast = INADDR_BROADCAST;
    if (std::find(out.begin(), out.end(), globalBcast) == out.end()) {
        out.push_back(globalBcast);
    }
    return out;
}

inline bool ParseDiscoveryPacket(const char* data, size_t len, const std::string& ip,
                                 double rttMs, Ps5DiscoveredHost& outHost) {
    std::string text(data, len);
    std::istringstream iss(text);
    std::string firstLine;
    if (!std::getline(iss, firstLine)) return false;
    if (!firstLine.empty() && firstLine.back() == '\r') firstLine.pop_back();

    // Expect "HTTP/1.1 200 Ok" or "HTTP/1.1 620 Server Standby"
    if (firstLine.rfind("HTTP/", 0) != 0) return false;
    int code = 0;
    size_t sp = firstLine.find(' ');
    if (sp != std::string::npos) {
        code = std::atoi(firstLine.c_str() + sp + 1);
    }
    if (code != 200 && code != 620) return false;

    outHost = Ps5DiscoveredHost{};
    outHost.ip = ip;
    outHost.rttMs = rttMs;
    outHost.state = (code == 200) ? Ps5PowerState::Ready : Ps5PowerState::Standby;

    std::string line;
    while (std::getline(iss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t colon = line.find(':');
        if (colon == std::string::npos) continue;
        std::string k = ToLowerAsciiStr(TrimAscii(line.substr(0, colon)));
        std::string v = TrimAscii(line.substr(colon + 1));
        if (k == "host-name") outHost.hostName = v;
        else if (k == "host-id") outHost.hostId = v;
        else if (k == "host-type") outHost.hostType = v;
        else if (k == "system-version") outHost.systemVersion = v;
        else if (k == "running-app-name") outHost.runningAppName = v;
        else if (k == "running-app-titleid") outHost.runningAppTitleId = v;
    }

    if (outHost.hostName.empty()) outHost.hostName = "PlayStation 5";
    return true;
}

/**
 * Local-network-only PS5 auto-discovery over UDP port 9302.
 */
inline std::vector<Ps5DiscoveredHost> DiscoverPs5OnLan(int timeoutMs = 2200) {
    std::vector<Ps5DiscoveredHost> found;

    SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCKET) return found;

    BOOL bcast = TRUE;
    setsockopt(sock, SOL_SOCKET, SO_BROADCAST, reinterpret_cast<const char*>(&bcast), sizeof(bcast));

    sockaddr_in bindAddr{};
    bindAddr.sin_family = AF_INET;
    bindAddr.sin_addr.s_addr = htonl(INADDR_ANY);
    bindAddr.sin_port = 0;
    bind(sock, reinterpret_cast<sockaddr*>(&bindAddr), sizeof(bindAddr));

    const std::string srch =
        "SRCH * HTTP/1.1\n"
        "device-discovery-protocol-version:00030010\n";

    auto addrs = CollectLanBroadcastAddrs();
    LARGE_INTEGER freq{}, tStart{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&tStart);

    auto sendAllBroadcasts = [&]() {
        for (uint32_t baddr : addrs) {
            sockaddr_in dst{};
            dst.sin_family = AF_INET;
            dst.sin_port = htons(kDiscoveryPortPs5);
            dst.sin_addr.s_addr = baddr;
            sendto(sock, srch.data(), static_cast<int>(srch.size()), 0,
                   reinterpret_cast<sockaddr*>(&dst), sizeof(dst));
        }
    };

    sendAllBroadcasts();
    ULONGLONG startMs = GetTickCount64();
    ULONGLONG lastSendMs = startMs;

    while (true) {
        ULONGLONG nowMs = GetTickCount64();
        if (nowMs - startMs >= static_cast<ULONGLONG>(timeoutMs)) break;

        // Re-send discovery once halfway through in case of Wi-Fi UDP packet drop
        if (nowMs - lastSendMs >= 900ULL) {
            sendAllBroadcasts();
            lastSendMs = nowMs;
        }

        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(sock, &rfds);
        timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 120000;
        int ready = select(0, &rfds, nullptr, nullptr, &tv);
        if (ready <= 0) continue;

        char buf[2048];
        sockaddr_in from{};
        int fromLen = sizeof(from);
        int n = recvfrom(sock, buf, sizeof(buf) - 1, 0, reinterpret_cast<sockaddr*>(&from), &fromLen);
        if (n <= 0) continue;

        LARGE_INTEGER tNow{};
        QueryPerformanceCounter(&tNow);
        double rttMs = static_cast<double>(tNow.QuadPart - tStart.QuadPart) * 1000.0 /
                       static_cast<double>(freq.QuadPart);
        if (rttMs > 999.0) rttMs = 0.0;

        char ipBuf[INET_ADDRSTRLEN]{};
        inet_ntop(AF_INET, &from.sin_addr, ipBuf, sizeof(ipBuf));
        std::string ipStr(ipBuf);

        Ps5DiscoveredHost h;
        if (ParseDiscoveryPacket(buf, static_cast<size_t>(n), ipStr, rttMs, h)) {
            bool dup = false;
            for (auto& existing : found) {
                if (existing.ip == h.ip) {
                    existing = h;
                    dup = true;
                    break;
                }
            }
            if (!dup) found.push_back(h);
        }
    }

    closesocket(sock);
    return found;
}

/**
 * Probes a single PS5 IPv4 address on LAN UDP 9302 (measures real RTT latency,
 * returns Awake/RestMode/Offline and currently running app name/title ID).
 */
inline bool ProbePs5Host(const std::string& ip, Ps5DiscoveredHost& outHost,
                         std::string& outError, int timeoutMs = 1500) {
    outHost = Ps5DiscoveredHost{};
    outHost.ip = ip;
    outError.clear();

    if (!IsValidIpv4(ip)) {
        outError = "Invalid IPv4 address. On your PS5, check Settings > Network > Connection Status > View Connection Status (example: 192.168.1.42).";
        return false;
    }

    SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCKET) {
        outError = "Could not open Windows UDP socket.";
        return false;
    }

    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(kDiscoveryPortPs5);
    inet_pton(AF_INET, ip.c_str(), &dst.sin_addr);

    const std::string srch =
        "SRCH * HTTP/1.1\n"
        "device-discovery-protocol-version:00030010\n";

    LARGE_INTEGER freq{}, t0{};
    QueryPerformanceFrequency(&freq);
    QueryPerformanceCounter(&t0);

    int sent = sendto(sock, srch.data(), static_cast<int>(srch.size()), 0,
                      reinterpret_cast<sockaddr*>(&dst), sizeof(dst));
    if (sent <= 0) {
        closesocket(sock);
        outError = "Could not send discovery packet to " + ip + ". Make sure this PC is connected to your home network (and VPN is off).";
        return false;
    }

    ULONGLONG startMs = GetTickCount64();
    bool gotReply = false;
    while (GetTickCount64() - startMs < static_cast<ULONGLONG>(timeoutMs)) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(sock, &rfds);
        timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 120000;
        int ready = select(0, &rfds, nullptr, nullptr, &tv);
        if (ready <= 0) continue;

        char buf[2048];
        sockaddr_in from{};
        int fromLen = sizeof(from);
        int n = recvfrom(sock, buf, sizeof(buf) - 1, 0, reinterpret_cast<sockaddr*>(&from), &fromLen);
        if (n <= 0) continue;

        LARGE_INTEGER t1{};
        QueryPerformanceCounter(&t1);
        double rttMs = static_cast<double>(t1.QuadPart - t0.QuadPart) * 1000.0 /
                       static_cast<double>(freq.QuadPart);

        char ipBuf[INET_ADDRSTRLEN]{};
        inet_ntop(AF_INET, &from.sin_addr, ipBuf, sizeof(ipBuf));
        if (ParseDiscoveryPacket(buf, static_cast<size_t>(n), std::string(ipBuf), rttMs, outHost)) {
            gotReply = true;
            break;
        }
    }

    closesocket(sock);
    if (!gotReply) {
        outError = "No response from PS5 at " + ip +
                   ". Check that: (1) PS5 is ON or in Rest Mode with 'Stay Connected to the Internet' enabled, "
                   "(2) Remote Play is turned ON, (3) PC and PS5 are on the same home Wi-Fi/router (not Guest Wi-Fi or VPN), "
                   "and (4) Windows Firewall allows UDP port 9302.";
        return false;
    }
    return true;
}

/**
 * Extracts the 64-bit user-credential from rpRegistKey (null-padded ASCII hex string)
 * and sends the official PS5 Wakeup packet to UDP port 9302.
 */
inline bool WakePs5Host(const std::string& ip, const std::array<uint8_t, 16>& rpRegistKey,
                        std::string& outError) {
    outError.clear();
    if (!IsValidIpv4(ip)) {
        outError = "Invalid PS5 IP address.";
        return false;
    }

    char keyStr[17]{};
    std::memcpy(keyStr, rpRegistKey.data(), 16);
    keyStr[16] = '\0';
    char* endPtr = nullptr;
    uint64_t credential = std::strtoull(keyStr, &endPtr, 16);
    SecureZeroMemory(keyStr, sizeof(keyStr));
    if (credential == 0) {
        outError = "Saved PS5 registration key is missing or invalid. Re-run the Setup Wizard.";
        return false;
    }

    SOCKET sock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (sock == INVALID_SOCKET) {
        outError = "Failed to open UDP socket for PS5 wakeup.";
        return false;
    }

    sockaddr_in dst{};
    dst.sin_family = AF_INET;
    dst.sin_port = htons(kDiscoveryPortPs5);
    inet_pton(AF_INET, ip.c_str(), &dst.sin_addr);

    char pkt[256];
    int len = std::snprintf(
        pkt, sizeof(pkt),
        "WAKEUP * HTTP/1.1\n"
        "client-type:vr\n"
        "auth-type:R\n"
        "model:w\n"
        "app-type:r\n"
        "user-credential:%llu\n"
        "device-discovery-protocol-version:%s\n",
        static_cast<unsigned long long>(credential),
        kDiscoveryVersionPs5);

    int sent = sendto(sock, pkt, len, 0, reinterpret_cast<sockaddr*>(&dst), sizeof(dst));
    SecureZeroMemory(pkt, sizeof(pkt));
    closesocket(sock);
    if (sent <= 0) {
        outError = "Failed to send PS5 Rest Mode wakeup packet (network or firewall blocked UDP 9302).";
        return false;
    }
    return true;
}

// ==================== WINDOWS CNG (BCRYPT) CRYPTO HELPERS FOR PS5 REGISTRATION ====================

inline bool BcryptRandomBytes(uint8_t* dst, size_t len) {
    return BCRYPT_SUCCESS(BCryptGenRandom(nullptr, dst, static_cast<ULONG>(len), BCRYPT_USE_SYSTEM_PREFERRED_RNG));
}

inline bool BcryptHmacSha256(const uint8_t* key, size_t keyLen,
                             const uint8_t* data, size_t dataLen,
                             uint8_t out32[32]) {
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_HASH_HANDLE hHash = nullptr;
    bool ok = false;

    if (BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_SHA256_ALGORITHM, nullptr, BCRYPT_ALG_HANDLE_HMAC_FLAG))) {
        DWORD objLen = 0, cbRes = 0;
        if (BCRYPT_SUCCESS(BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objLen), sizeof(objLen), &cbRes, 0)) && objLen > 0) {
            std::vector<BYTE> obj(objLen);
            if (BCRYPT_SUCCESS(BCryptCreateHash(hAlg, &hHash, obj.data(), objLen,
                                                const_cast<PUCHAR>(key), static_cast<ULONG>(keyLen), 0))) {
                if (BCRYPT_SUCCESS(BCryptHashData(hHash, const_cast<PUCHAR>(data), static_cast<ULONG>(dataLen), 0)) &&
                    BCRYPT_SUCCESS(BCryptFinishHash(hHash, out32, 32, 0))) {
                    ok = true;
                }
                BCryptDestroyHash(hHash);
            }
        }
        BCryptCloseAlgorithmProvider(hAlg, 0);
    }
    return ok;
}

/**
 * AES-128-CFB128 encrypt/decrypt implemented directly over Windows CNG AES-128-ECB block primitive.
 */
inline bool BcryptAes128Cfb128(const uint8_t key16[16], const uint8_t iv16[16],
                               const uint8_t* in, uint8_t* out, size_t sz, bool encrypt) {
    BCRYPT_ALG_HANDLE hAlg = nullptr;
    BCRYPT_KEY_HANDLE hKey = nullptr;
    bool ok = false;

    if (!BCRYPT_SUCCESS(BCryptOpenAlgorithmProvider(&hAlg, BCRYPT_AES_ALGORITHM, nullptr, 0)))
        return false;

    if (BCRYPT_SUCCESS(BCryptSetProperty(hAlg, BCRYPT_CHAINING_MODE,
                                         reinterpret_cast<PUCHAR>(const_cast<wchar_t*>(BCRYPT_CHAIN_MODE_ECB)),
                                         sizeof(BCRYPT_CHAIN_MODE_ECB), 0))) {
        DWORD objLen = 0, cbRes = 0;
        if (BCRYPT_SUCCESS(BCryptGetProperty(hAlg, BCRYPT_OBJECT_LENGTH, reinterpret_cast<PUCHAR>(&objLen), sizeof(objLen), &cbRes, 0)) && objLen > 0) {
            std::vector<BYTE> keyObj(objLen);
            if (BCRYPT_SUCCESS(BCryptGenerateSymmetricKey(hAlg, &hKey, keyObj.data(), objLen,
                                                          const_cast<PUCHAR>(key16), 16, 0))) {
                uint8_t feedback[16];
                std::memcpy(feedback, iv16, 16);
                ok = true;

                size_t offset = 0;
                while (offset < sz) {
                    uint8_t keystream[16]{};
                    ULONG outLen = 0;
                    if (!BCRYPT_SUCCESS(BCryptEncrypt(hKey, feedback, 16, nullptr, nullptr, 0,
                                                      keystream, 16, &outLen, 0)) || outLen != 16) {
                        ok = false;
                        break;
                    }
                    size_t chunk = std::min<size_t>(16, sz - offset);
                    uint8_t nextFeedback[16]{};
                    for (size_t j = 0; j < chunk; ++j) {
                        uint8_t inByte = in[offset + j];
                        uint8_t outByte = static_cast<uint8_t>(inByte ^ keystream[j]);
                        out[offset + j] = outByte;
                        nextFeedback[j] = encrypt ? outByte : inByte;
                    }
                    std::memcpy(feedback, nextFeedback, 16);
                    offset += chunk;
                }
                SecureZeroMemory(feedback, sizeof(feedback));
                BCryptDestroyKey(hKey);
            }
        }
    }
    BCryptCloseAlgorithmProvider(hAlg, 0);
    return ok;
}

inline bool Ps5RegistCrypt(const uint8_t bright[16], const uint8_t ambassador[16],
                           const uint8_t* in, uint8_t* out, size_t sz, bool encrypt) {
    static const uint8_t kHmacKeyPs5[16] = {
        0x46, 0x46, 0x87, 0xb3, 0x49, 0xca, 0x8c, 0xe8,
        0x59, 0xc5, 0x27, 0x0f, 0x5d, 0x7a, 0x69, 0xd6
    };
    uint8_t ivInput[24]{};
    std::memcpy(ivInput, ambassador, 16);
    // counter = 0 -> trailing 8 bytes are 0
    uint8_t hmac[32]{};
    if (!BcryptHmacSha256(kHmacKeyPs5, 16, ivInput, sizeof(ivInput), hmac)) return false;
    bool ok = BcryptAes128Cfb128(bright, hmac, in, out, sz, encrypt);
    SecureZeroMemory(hmac, sizeof(hmac));
    return ok;
}

/**
 * Performs native local-network PS5 Link Device Registration (UDP 9295 SRC3/RES3 +
 * TCP 9295 POST /sie/ps5/rp/sess/rgst) matching PS5 RP-Version 1.0 protocol.
 *
 * Only uses the public 8-byte PSN Account ID + ephemeral 8-digit Link Device PIN.
 * Never accepts or sends a PSN password.
 */
inline bool RegisterPs5Host(const std::string& ip,
                            const std::array<uint8_t, 8>& psnAccountId,
                            uint32_t pin8Digits,
                            Ps5Credentials& outCreds,
                            std::string& outError) {
    outError.clear();
    if (!IsValidIpv4(ip)) {
        outError = "Invalid PS5 IP address. Check Step 3 and verify your PS5 IPv4 address.";
        return false;
    }

    static const uint8_t kPs5Keys0[512] = {
        0x24, 0xd8, 0xc2, 0x69, 0x4c, 0x67, 0x78, 0x71, 0xee, 0x31, 0xbd, 0x2b, 0x83, 0xb2, 0x1d, 0x61,
        0xc9, 0xa7, 0x8e, 0xed, 0x9a, 0xd3, 0x6a, 0x6b, 0x5c, 0xc8, 0x35, 0x79, 0xa7, 0x24, 0xe2, 0x17,
        0x06, 0x60, 0x2e, 0xdf, 0xf4, 0xdb, 0x27, 0x10, 0x55, 0xd9, 0xea, 0x16, 0x4e, 0x90, 0x0c, 0xbf,
        0x40, 0x6f, 0x54, 0xa5, 0x31, 0x70, 0x2d, 0x5d, 0x1e, 0x27, 0xdf, 0x37, 0x40, 0xba, 0x9d, 0x5d,
        0xff, 0xe1, 0x05, 0x70, 0x80, 0xd4, 0xb7, 0xc2, 0x96, 0x7f, 0x2f, 0x42, 0xeb, 0x5a, 0x08, 0xde,
        0xc1, 0xb5, 0x52, 0x15, 0xf6, 0xb5, 0xf2, 0xd9, 0x69, 0xa5, 0xc7, 0xc4, 0x7f, 0x46, 0x64, 0xa4,
        0xfd, 0x46, 0x98, 0xa7, 0xe1, 0x2a, 0x8e, 0x6f, 0xaf, 0x65, 0x42, 0x28, 0xb9, 0xc2, 0x6f, 0x3e,
        0xe3, 0xe4, 0x4e, 0xe4, 0x5b, 0x9d, 0x60, 0x10, 0xb8, 0x5a, 0xb0, 0x7d, 0x04, 0x0c, 0x4c, 0x24,
        0x78, 0xbd, 0xb8, 0xba, 0xdb, 0x8f, 0xe3, 0xa0, 0x75, 0x6d, 0x28, 0xc2, 0x33, 0x5b, 0x32, 0x83,
        0xdd, 0x51, 0xb0, 0xa5, 0x8d, 0x09, 0x66, 0xe4, 0x5c, 0xb8, 0x70, 0x0b, 0xe6, 0x82, 0x14, 0xb6,
        0xd2, 0xb0, 0xc2, 0xe0, 0x55, 0xf3, 0x84, 0xad, 0x9d, 0x3a, 0xf8, 0x77, 0xf5, 0x9d, 0x9a, 0xa9,
        0x7d, 0xf1, 0x45, 0x1b, 0x9b, 0x55, 0x25, 0xd8, 0xc1, 0xff, 0x03, 0xa5, 0x48, 0x0b, 0x1b, 0x19,
        0x0c, 0xbd, 0xe0, 0xcd, 0x48, 0xf3, 0x2c, 0x99, 0x19, 0xd6, 0xb8, 0xbb, 0xd6, 0x35, 0x43, 0x6f,
        0x71, 0xe3, 0xef, 0x3e, 0x97, 0xb8, 0xe9, 0x40, 0xa8, 0x47, 0xe0, 0xe0, 0x01, 0x16, 0x9d, 0xa7,
        0xe5, 0x94, 0x4b, 0x1d, 0xd2, 0x80, 0xa2, 0x7f, 0xf2, 0x98, 0x10, 0x38, 0x0d, 0xb8, 0x56, 0xc3,
        0x7a, 0x4b, 0x4c, 0x85, 0xec, 0x2f, 0x23, 0x89, 0xaf, 0xd5, 0xba, 0x9a, 0xad, 0xb0, 0x61, 0x9c,
        0x51, 0xb4, 0x6d, 0x02, 0x49, 0x26, 0xa4, 0x34, 0x84, 0x20, 0x35, 0x30, 0x23, 0x0a, 0x47, 0x14,
        0x32, 0x1a, 0x96, 0x0e, 0xe8, 0x0f, 0x96, 0x96, 0xd4, 0xba, 0x68, 0x3a, 0x67, 0x15, 0x74, 0xe0,
        0xd6, 0x60, 0x4c, 0x68, 0x50, 0x73, 0x14, 0x2f, 0x11, 0x59, 0xac, 0xc8, 0x32, 0xd1, 0xdb, 0x4c,
        0x8a, 0x94, 0x75, 0x33, 0x61, 0xd1, 0xd4, 0xfd, 0xaa, 0x6a, 0x61, 0x68, 0xd8, 0xae, 0x31, 0x4f,
        0xb8, 0x07, 0x7b, 0x27, 0x0f, 0xf9, 0x0b, 0xb0, 0xc2, 0x64, 0xb3, 0x72, 0xea, 0x8b, 0x87, 0x40,
        0x09, 0xb4, 0x82, 0xb4, 0xad, 0x76, 0xf9, 0x36, 0x05, 0x60, 0x89, 0xc8, 0x20, 0xeb, 0xa5, 0xf1,
        0x51, 0x0b, 0x27, 0xa7, 0xf0, 0x76, 0x84, 0x96, 0xeb, 0xb1, 0x2e, 0xc2, 0x85, 0x28, 0xbc, 0x48,
        0x34, 0xd4, 0x01, 0x8d, 0x5b, 0x25, 0x54, 0xe0, 0xc4, 0x4f, 0xa0, 0xfa, 0x99, 0x8d, 0x6d, 0x7a,
        0x64, 0xb1, 0xa9, 0x5d, 0xa4, 0xf9, 0xf5, 0x22, 0xeb, 0x9a, 0xf4, 0xa8, 0x7a, 0x78, 0x4b, 0x7f,
        0xe2, 0x8b, 0x04, 0x50, 0x43, 0x7d, 0x26, 0x2d, 0x19, 0x98, 0x38, 0x6a, 0x4f, 0x2d, 0x30, 0x15,
        0x2e, 0x4f, 0xcd, 0xb9, 0xce, 0x9e, 0x8d, 0x12, 0xc9, 0xfe, 0x33, 0x8b, 0x84, 0xce, 0x5b, 0x40,
        0xe3, 0x7f, 0x72, 0x6d, 0x6c, 0x8a, 0x6a, 0x9e, 0x54, 0xf1, 0xe3, 0x64, 0x5d, 0x6e, 0x7f, 0xac,
        0x1a, 0xe7, 0xf7, 0xfa, 0x00, 0x22, 0xed, 0x2b, 0x23, 0xfa, 0x58, 0xc5, 0xeb, 0x44, 0x92, 0x5d,
        0xcc, 0xaa, 0x82, 0x9f, 0x23, 0xfb, 0xa6, 0xc9, 0x65, 0x2a, 0xe0, 0x79, 0x12, 0x65, 0x2c, 0x34,
        0xc5, 0x23, 0x16, 0xc9, 0xcc, 0x05, 0x30, 0xf3, 0x96, 0x0b, 0x90, 0x67, 0x1a, 0xa7, 0x69, 0x4c,
        0x3e, 0x43, 0x24, 0x9d, 0x4e, 0x68, 0xbd, 0x8b, 0x75, 0x6e, 0x9d, 0x07, 0x6f, 0x1a, 0x6a, 0xba
    };

    static const uint8_t kPs5Keys1[512] = {
        0x79, 0x4d, 0x78, 0x30, 0xfe, 0x10, 0x52, 0x4c, 0xa8, 0x90, 0x5b, 0x9a, 0x7e, 0x5f, 0xd3, 0xe1,
        0x13, 0xe0, 0xf1, 0x0f, 0xa3, 0xe7, 0xbb, 0x45, 0x7f, 0xdc, 0x8e, 0xd5, 0xf1, 0x04, 0x5c, 0x78,
        0x51, 0xef, 0xf8, 0x65, 0x59, 0x03, 0x39, 0x84, 0x37, 0xae, 0x59, 0xdf, 0x23, 0xb6, 0x60, 0x34,
        0xe6, 0x4b, 0xe2, 0xf5, 0x4c, 0x13, 0xc6, 0xda, 0xf9, 0xfd, 0xb3, 0x65, 0x84, 0xd6, 0x45, 0xec,
        0x2c, 0x00, 0xf2, 0xed, 0xdc, 0xcb, 0x93, 0x6e, 0x61, 0x46, 0xe5, 0xd6, 0x01, 0x94, 0xee, 0x78,
        0x85, 0x0e, 0x68, 0x5e, 0xb5, 0x5b, 0xcd, 0xd3, 0x63, 0x41, 0xfc, 0x81, 0x43, 0x1c, 0x6f, 0x7c,
        0xba, 0xe8, 0xbd, 0x86, 0x31, 0xd5, 0x70, 0x7f, 0xb5, 0x4a, 0x90, 0x3e, 0x84, 0xe1, 0x71, 0xe0,
        0x02, 0x99, 0xf4, 0x71, 0xe7, 0x02, 0xed, 0x36, 0xaf, 0xde, 0x56, 0xc2, 0x90, 0xe0, 0xae, 0xc2,
        0xf9, 0xaf, 0x53, 0xc6, 0xd8, 0x62, 0x16, 0x32, 0x27, 0xfb, 0x6e, 0x9b, 0x48, 0xc6, 0xea, 0xff,
        0x6f, 0x78, 0x02, 0x22, 0x98, 0x2c, 0x1f, 0xbf, 0xb0, 0x8e, 0xa9, 0x39, 0xbc, 0xdf, 0x17, 0xde,
        0xd7, 0x0e, 0xe1, 0x7a, 0x01, 0x0e, 0xc3, 0x87, 0xfc, 0xaa, 0xe4, 0x6b, 0x0f, 0x5b, 0x0a, 0xf1,
        0x18, 0x19, 0x8a, 0xe5, 0x2c, 0x36, 0x9b, 0x40, 0x30, 0x99, 0x24, 0x94, 0x48, 0xd7, 0x47, 0xb2,
        0xaf, 0x6b, 0x8c, 0x40, 0x9e, 0x4d, 0x6d, 0x34, 0x07, 0xc1, 0x26, 0x2f, 0xbb, 0x14, 0xf7, 0xbc,
        0x36, 0x52, 0xbd, 0x84, 0xfe, 0x4a, 0x9a, 0xf4, 0x8a, 0xdb, 0x34, 0x89, 0xaa, 0xf1, 0x0d, 0x94,
        0x0b, 0x92, 0xf4, 0x1c, 0xe4, 0x6c, 0x79, 0x2d, 0x6e, 0xc0, 0x19, 0x0a, 0xd5, 0x55, 0x94, 0x14,
        0x05, 0x13, 0xc2, 0x62, 0x23, 0xb3, 0xd4, 0x26, 0xc4, 0x44, 0x56, 0x7a, 0xcd, 0x1c, 0xea, 0xd4,
        0x74, 0xb9, 0x36, 0x40, 0x9f, 0x08, 0xfb, 0x49, 0x62, 0x05, 0x92, 0x98, 0xad, 0x1d, 0x9f, 0x8a,
        0x76, 0x8b, 0xd4, 0x0f, 0x21, 0x40, 0x76, 0xb6, 0x16, 0x91, 0x45, 0x93, 0x66, 0xcc, 0x12, 0xea,
        0x4d, 0xf4, 0x09, 0xe2, 0xac, 0x33, 0xd0, 0x6f, 0x43, 0x51, 0x07, 0x3e, 0xd7, 0x95, 0x2c, 0x1e,
        0x1f, 0x0c, 0x24, 0xb3, 0x0e, 0x3a, 0xef, 0x95, 0xf5, 0xeb, 0x77, 0xdd, 0x20, 0xf2, 0x35, 0x98,
        0xf2, 0xae, 0xa9, 0x66, 0xe6, 0x13, 0xef, 0x5d, 0x3a, 0x2d, 0x66, 0xed, 0xe2, 0x1e, 0xe9, 0x32,
        0x4a, 0x40, 0xbf, 0x37, 0xc6, 0x70, 0x29, 0xd9, 0x8c, 0xa1, 0x61, 0x4a, 0x29, 0x3d, 0xc7, 0x55,
        0x9c, 0x94, 0x9e, 0xc9, 0x11, 0x45, 0x10, 0x28, 0xa7, 0x27, 0xd1, 0xd3, 0xd0, 0x84, 0x79, 0xc7,
        0xa9, 0xb0, 0xf6, 0xaf, 0x45, 0x8c, 0x3c, 0xd4, 0xdf, 0x3b, 0xf7, 0x0d, 0xa2, 0x4f, 0x13, 0x97,
        0x78, 0x27, 0xf0, 0x48, 0xc0, 0xa5, 0xab, 0x83, 0x01, 0x05, 0xd0, 0x12, 0xd7, 0x1e, 0x12, 0x3a,
        0x4e, 0x98, 0x77, 0xae, 0xba, 0xb1, 0x4e, 0xb5, 0x3b, 0x59, 0xca, 0x6d, 0xa5, 0x11, 0x80, 0x91,
        0x9c, 0x07, 0x69, 0x59, 0x5a, 0x53, 0x70, 0x7c, 0x95, 0x97, 0x11, 0x6d, 0x66, 0x8d, 0xa3, 0xbd,
        0xbb, 0x2d, 0xb0, 0xbf, 0x9b, 0x10, 0xcb, 0xc7, 0x0f, 0x5b, 0x7e, 0x67, 0xe2, 0xb0, 0x4b, 0xba,
        0x10, 0x12, 0xb9, 0xbc, 0x97, 0xfd, 0x48, 0xe4, 0x8a, 0xc1, 0x0f, 0xa1, 0x30, 0x9d, 0x56, 0x20,
        0x24, 0x1a, 0x7d, 0x5b, 0xa0, 0xb4, 0xbe, 0x9d, 0x38, 0x4f, 0xb4, 0x56, 0xa8, 0x4d, 0x13, 0x7c,
        0x44, 0xe8, 0x84, 0x97, 0xeb, 0x78, 0x2c, 0x52, 0x85, 0xe4, 0xa2, 0xf6, 0xf3, 0xd9, 0x71, 0x9e,
        0xee, 0xb8, 0x11, 0x47, 0xfb, 0xa9, 0x1b, 0xc7, 0x40, 0xc6, 0xe1, 0x19, 0x6d, 0x50, 0xa1, 0x2a
    };

    // 1. Build PS5 registration payload (0x1e0 preamble + encrypted inner headers)
    uint8_t ambassador[16]{};
    if (!BcryptRandomBytes(ambassador, sizeof(ambassador))) {
        outError = "Windows random number generator failed.";
        return false;
    }

    uint8_t payload[0x400]{};
    static constexpr size_t kInnerOff = 0x1e0;
    std::memset(payload, 'A', kInnerOff);

    size_t key0Off = payload[0x18D] & 0x1F;
    size_t key1Off = payload[0] >> 3;

    uint8_t bright[16]{};
    for (size_t i = 0; i < 16; ++i) {
        bright[i] = kPs5Keys0[i * 0x20 + key0Off];
    }
    bright[0xC] ^= static_cast<uint8_t>((pin8Digits >> 24) & 0xFF);
    bright[0xD] ^= static_cast<uint8_t>((pin8Digits >> 16) & 0xFF);
    bright[0xE] ^= static_cast<uint8_t>((pin8Digits >> 8) & 0xFF);
    bright[0xF] ^= static_cast<uint8_t>((pin8Digits) & 0xFF);

    uint8_t aeropause[16]{};
    for (size_t i = 0; i < 16; ++i) {
        uint8_t k = kPs5Keys1[i * 0x20 + key1Off];
        aeropause[i] = static_cast<uint8_t>((ambassador[i] ^ k) + static_cast<uint8_t>(-0x2d) + static_cast<uint8_t>(i));
    }
    std::memcpy(payload + 0xC7, aeropause + 8, 8);
    std::memcpy(payload + 0x191, aeropause, 8);

    std::string accB64 = ps5_codec::Base64Encode(psnAccountId.data(), psnAccountId.size());
    static const char* kClientType = "dabfa2ec873de5839bee8d3f4c0239c4282c07c25c6077a2931afcf0adc0d34f";
    int innerLen = std::snprintf(
        reinterpret_cast<char*>(payload + kInnerOff), sizeof(payload) - kInnerOff,
        "Client-Type: %s\r\n"
        "Np-AccountId: %s\r\n",
        kClientType, accB64.c_str());
    if (innerLen <= 0 || kInnerOff + static_cast<size_t>(innerLen) >= sizeof(payload)) {
        outError = "Failed formatting registration payload.";
        return false;
    }
    if (!Ps5RegistCrypt(bright, ambassador, payload + kInnerOff, payload + kInnerOff,
                        static_cast<size_t>(innerLen), true)) {
        outError = "Windows CNG encryption failed while preparing PS5 link request.";
        return false;
    }
    size_t payloadSize = kInnerOff + static_cast<size_t>(innerLen);

    // 2. Step A: UDP port 9295 SRC3 -> RES3 handshake (verifies Link Device screen is open!)
    sockaddr_in dstAddr{};
    dstAddr.sin_family = AF_INET;
    dstAddr.sin_port = htons(kRegistPort);
    inet_pton(AF_INET, ip.c_str(), &dstAddr.sin_addr);

    SOCKET udpSock = socket(AF_INET, SOCK_DGRAM, IPPROTO_UDP);
    if (udpSock == INVALID_SOCKET) {
        outError = "Failed creating UDP socket for PS5 registration.";
        return false;
    }
    if (connect(udpSock, reinterpret_cast<sockaddr*>(&dstAddr), sizeof(dstAddr)) != 0) {
        closesocket(udpSock);
        outError = "Could not connect to PS5 at " + ip + ". Verify PC and PS5 are on the same home Wi-Fi/router.";
        return false;
    }

    const char src3[5] = "SRC3";
    if (send(udpSock, src3, 5, 0) <= 0) {
        closesocket(udpSock);
        outError = "Failed sending link handshake to PS5. Check Windows Firewall and your network connection.";
        return false;
    }

    bool gotRes3 = false;
    bool refused = false;
    ULONGLONG t0 = GetTickCount64();
    while (GetTickCount64() - t0 < 3500ULL) {
        fd_set rfds;
        FD_ZERO(&rfds);
        FD_SET(udpSock, &rfds);
        timeval tv{};
        tv.tv_sec = 0;
        tv.tv_usec = 150000;
        int r = select(0, &rfds, nullptr, nullptr, &tv);
        if (r <= 0) continue;

        char rbuf[256]{};
        int n = recv(udpSock, rbuf, sizeof(rbuf) - 1, 0);
        if (n < 0) {
            if (WSAGetLastError() == WSAECONNRESET) refused = true;
            break;
        }
        if (n >= 4 && std::memcmp(rbuf, "RES3", 4) == 0) {
            gotRes3 = true;
            break;
        }
    }
    closesocket(udpSock);

    if (!gotRes3) {
        if (refused) {
            outError = "Your PS5 refused the link request. Make sure the 'Link Device' 8-digit PIN screen "
                       "(Settings > System > Remote Play > Link Device) is STILL OPEN on your TV while clicking Link!";
        } else {
            outError = "PS5 did not answer the Link Device search (UDP 9295). Check that: "
                       "(1) the 8-digit PIN screen is currently open on your PS5, "
                       "(2) Enable Remote Play is ON, (3) PC and PS5 are on the same Wi-Fi/router, "
                       "and (4) Windows Firewall allows ViceBox X.";
        }
        return false;
    }

    Sleep(120); // PS5 opens TCP 9295 right after RES3

    // 3. Step B: TCP port 9295 POST /sie/ps5/rp/sess/rgst
    SOCKET tcpSock = socket(AF_INET, SOCK_STREAM, IPPROTO_TCP);
    if (tcpSock == INVALID_SOCKET) {
        outError = "Failed creating TCP socket for PS5 registration.";
        return false;
    }
    DWORD ioTimeout = 5000;
    setsockopt(tcpSock, SOL_SOCKET, SO_RCVTIMEO, reinterpret_cast<const char*>(&ioTimeout), sizeof(ioTimeout));
    setsockopt(tcpSock, SOL_SOCKET, SO_SNDTIMEO, reinterpret_cast<const char*>(&ioTimeout), sizeof(ioTimeout));

    if (connect(tcpSock, reinterpret_cast<sockaddr*>(&dstAddr), sizeof(dstAddr)) != 0) {
        closesocket(tcpSock);
        outError = "Could not connect to PS5 registration port (TCP 9295). Keep the Link Device screen open on your PS5 and check Windows Firewall.";
        return false;
    }

    char reqHdr[512];
    int hdrLen = std::snprintf(
        reqHdr, sizeof(reqHdr),
        "POST /sie/ps5/rp/sess/rgst HTTP/1.1\r\n HTTP/1.1\r\n"
        "HOST: 10.0.2.15\r\n"
        "User-Agent: remoteplay Windows\r\n"
        "Connection: close\r\n"
        "Content-Length: %llu\r\n"
        "RP-Version: 1.0\r\n"
        "\r\n",
        static_cast<unsigned long long>(payloadSize));

    auto sendAllTcp = [](SOCKET s, const uint8_t* d, size_t n) -> bool {
        size_t sent = 0;
        while (sent < n) {
            int r = send(s, reinterpret_cast<const char*>(d + sent), static_cast<int>(n - sent), 0);
            if (r <= 0) return false;
            sent += static_cast<size_t>(r);
        }
        return true;
    };

    bool sentOk = sendAllTcp(tcpSock, reinterpret_cast<const uint8_t*>(reqHdr), static_cast<size_t>(hdrLen)) &&
                  sendAllTcp(tcpSock, payload, payloadSize);
    SecureZeroMemory(payload, sizeof(payload));
    if (!sentOk) {
        closesocket(tcpSock);
        outError = "Network connection dropped while sending Link PIN to PS5. Try clicking Link again.";
        return false;
    }

    std::string respRaw;
    char rbuf[2048];
    while (respRaw.size() < 8192) {
        int n = recv(tcpSock, rbuf, sizeof(rbuf), 0);
        if (n <= 0) break;
        respRaw.append(rbuf, static_cast<size_t>(n));
    }
    closesocket(tcpSock);

    size_t hdrEnd = respRaw.find("\r\n\r\n");
    if (hdrEnd == std::string::npos) {
        outError = "PS5 closed the registration connection without a valid reply. Re-open Link Device on your PS5 and try again.";
        return false;
    }

    std::string respHdrBlock = respRaw.substr(0, hdrEnd);
    std::string respBody = respRaw.substr(hdrEnd + 4);

    // Parse HTTP response status & RP-Application-Reason
    int httpCode = 0;
    uint32_t appReason = 0;
    {
        std::istringstream iss(respHdrBlock);
        std::string line;
        if (std::getline(iss, line)) {
            size_t sp = line.find(' ');
            if (sp != std::string::npos) httpCode = std::atoi(line.c_str() + sp + 1);
        }
        while (std::getline(iss, line)) {
            if (!line.empty() && line.back() == '\r') line.pop_back();
            size_t col = line.find(':');
            if (col == std::string::npos) continue;
            if (ToLowerAsciiStr(TrimAscii(line.substr(0, col))) == "rp-application-reason") {
                appReason = static_cast<uint32_t>(std::strtoul(TrimAscii(line.substr(col + 1)).c_str(), nullptr, 16));
            }
        }
    }

    if (httpCode != 200) {
        if (httpCode == 403 || appReason == 0x80108b09u || appReason == 0x80108b0eu) {
            outError = "PS5 rejected the link request (wrong 8-digit PIN, expired code, or wrong PSN Account ID). "
                       "Generate a fresh 8-digit code on your PS5 (Settings > System > Remote Play > Link Device) "
                       "and verify your base64 PSN Account ID in Step 4.";
        } else if (appReason == 0x80108b02u) {
            outError = "Remote Play is disabled on your PS5. Go to Settings > System > Remote Play and turn Enable Remote Play ON.";
        } else {
            char codeBuf[64];
            std::snprintf(codeBuf, sizeof(codeBuf), "HTTP %d (reason 0x%x)", httpCode, appReason);
            outError = std::string("PS5 registration failed (") + codeBuf +
                       "). Re-open Link Device on your PS5 for a fresh 8-digit PIN and double-check your Step 4 PSN Account ID.";
        }
        SecureZeroMemory(bright, sizeof(bright));
        SecureZeroMemory(ambassador, sizeof(ambassador));
        return false;
    }

    if (respBody.empty()) {
        outError = "PS5 returned an empty registration payload.";
        SecureZeroMemory(bright, sizeof(bright));
        SecureZeroMemory(ambassador, sizeof(ambassador));
        return false;
    }

    std::vector<uint8_t> decrypted(respBody.size());
    bool decOk = Ps5RegistCrypt(bright, ambassador,
                                reinterpret_cast<const uint8_t*>(respBody.data()),
                                decrypted.data(), respBody.size(), false);
    SecureZeroMemory(bright, sizeof(bright));
    SecureZeroMemory(ambassador, sizeof(ambassador));
    if (!decOk) {
        outError = "Failed to decrypt PS5 registration response.";
        return false;
    }

    std::string decText(reinterpret_cast<const char*>(decrypted.data()), decrypted.size());
    SecureZeroMemory(decrypted.data(), decrypted.size());

    Ps5Credentials creds;
    creds.ps5Ip = ip;
    creds.psnAccountIdB64 = accB64;
    creds.serverNickname = "PS5";
    bool gotMac = false, gotRegKey = false, gotRpKey = false;

    std::istringstream diss(decText);
    std::string line;
    while (std::getline(diss, line)) {
        if (!line.empty() && line.back() == '\r') line.pop_back();
        size_t col = line.find(':');
        if (col == std::string::npos) continue;
        std::string k = TrimAscii(line.substr(0, col));
        std::string v = TrimAscii(line.substr(col + 1));
        size_t parsed = 0;

        if (k == "PS5-Nickname" && !v.empty()) {
            creds.serverNickname = v;
        } else if (k == "PS5-RegistKey") {
            creds.rpRegistKey.fill(0);
            if (ps5_codec::HexToBytes(v, creds.rpRegistKey.data(), creds.rpRegistKey.size(), parsed) && parsed > 0) {
                gotRegKey = true;
            }
        } else if (k == "RP-Key") {
            if (ps5_codec::HexToBytes(v, creds.rpKey.data(), creds.rpKey.size(), parsed) && parsed == 16) {
                gotRpKey = true;
            }
        } else if (k == "RP-KeyType") {
            creds.rpKeyType = static_cast<uint32_t>(std::strtoul(v.c_str(), nullptr, 0));
        } else if (k == "PS5-Mac") {
            if (ps5_codec::HexToBytes(v, creds.serverMac.data(), creds.serverMac.size(), parsed) && parsed == 6) {
                gotMac = true;
            }
        }
    }
    SecureZeroMemory(&decText[0], decText.size());

    if (!gotRegKey || !gotRpKey || !gotMac) {
        creds.SecureWipe();
        outError = "PS5 registration reply was missing required pairing keys (wrong PIN or Account ID). Please retry with a fresh 8-digit PIN.";
        return false;
    }

    creds.hasRegistration = true;
    outCreds = creds;
    return true;
}

} // namespace ps5_proto
} // namespace vicebox

#endif // _WIN32
