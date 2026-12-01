#pragma once
#include <algorithm>
#include <cctype>
#include <string>

namespace vicebox {
// Chiaki's control TCP connection and decoder initialization precede the stream.
// v1.10.1 logs this message only after the stream-info handshake succeeds.
inline std::string ChiakiPlainLower(const std::string& line) {
    std::string out;
    for (size_t i = 0; i < line.size(); ++i) {
        if (line[i] == '\x1b' && i + 1 < line.size() && line[i + 1] == '[') {
            i += 2;
            while (i < line.size() && !(line[i] >= '@' && line[i] <= '~')) ++i;
            continue;
        }
        out += static_cast<char>(std::tolower(static_cast<unsigned char>(line[i])));
    }
    return out;
}
inline bool ChiakiStreamHandshakeComplete(const std::string& line) {
    return ChiakiPlainLower(line).find("streamconnection successfully received streaminfo") != std::string::npos;
}
inline bool ChiakiTransportFailure(const std::string& line) {
    const std::string s = ChiakiPlainLower(line);
    return s.find("takion failed to receive init ack") != std::string::npos ||
           s.find("streamconnection takion connect failed") != std::string::npos ||
           s.find("senkusha connect timeout") != std::string::npos;
}
inline std::string ChiakiTransportHelp() {
    return "Chiaki reached the PS5 control service, but the streaming handshake timed out. "
           "Check that the PC and PS5 are on the same local network (no guest isolation or VPN), "
           "and allow chiaki.exe through Windows Firewall on your private network. "
           "Restart the PS5 and router if needed. This does not prove which device blocked the connection.";
}
}
