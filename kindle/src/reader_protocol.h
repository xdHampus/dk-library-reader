#pragma once

#include <cerrno>
#include <cstdint>
#include <cstddef>
#include <sys/socket.h>

namespace reader_protocol {

constexpr std::size_t maxSettings = 512;
constexpr char settingsCommand[] = "/preferences ";
constexpr uint32_t maxBody = 12 * 1024 * 1024;

struct Response {
    uint32_t status;
    uint32_t mediaTypeSize;
    uint32_t bodySize;
};

inline bool writeAll(int fd, const void* data, size_t size) {
    auto* bytes = static_cast<const char*>(data);
    while (size) {
        const auto count = send(fd, bytes, size, MSG_NOSIGNAL);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return false;
        bytes += count;
        size -= count;
    }
    return true;
}

inline bool readAll(int fd, void* data, size_t size) {
    auto* bytes = static_cast<char*>(data);
    while (size) {
        const auto count = recv(fd, bytes, size, 0);
        if (count < 0 && errno == EINTR) continue;
        if (count <= 0) return false;
        bytes += count;
        size -= count;
    }
    return true;
}

} // namespace reader_protocol
