// ============================================================================
// sv_single_instance.cpp — abstract AF_UNIX socket IPC
// ============================================================================
#include "sv_single_instance.h"

#include <algorithm>
#include <cerrno>
#include <cstddef>
#include <cstring>
#include <poll.h>
#include <sys/socket.h>
#include <sys/un.h>
#include <unistd.h>

namespace svsi {

namespace {

std::string AbstractAddress(const std::string& name) {
    // Leading NUL => abstract namespace on Linux.
    return std::string(1, '\0') + "starview-" + name;
}

sockaddr_un MakeSockaddr(const std::string& addr, socklen_t& outLen) {
    sockaddr_un sa{};
    sa.sun_family = AF_UNIX;
    const size_t len = std::min(addr.size(), sizeof(sa.sun_path));
    std::memcpy(sa.sun_path, addr.data(), len);
    outLen = static_cast<socklen_t>(offsetof(sockaddr_un, sun_path) + len);
    return sa;
}

} // namespace

SingleInstance::~SingleInstance() {
    if (fd_ >= 0) ::close(fd_);
}

bool SingleInstance::Listen(const std::string& name) {
    if (fd_ >= 0) return true;
    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return false;
    socklen_t len = 0;
    sockaddr_un sa = MakeSockaddr(AbstractAddress(name), len);
    if (::bind(fd, reinterpret_cast<sockaddr*>(&sa), len) != 0) {
        ::close(fd);
        return false; // EADDRINUSE => another instance is running
    }
    if (::listen(fd, 8) != 0) {
        ::close(fd);
        return false;
    }
    fd_ = fd;
    return true;
}

bool SingleInstance::Send(const std::string& name, const std::string& payload) {
    int fd = ::socket(AF_UNIX, SOCK_STREAM | SOCK_CLOEXEC | SOCK_NONBLOCK, 0);
    if (fd < 0) return false;
    socklen_t len = 0;
    sockaddr_un sa = MakeSockaddr(AbstractAddress(name), len);
    if (::connect(fd, reinterpret_cast<sockaddr*>(&sa), len) != 0) {
        ::close(fd);
        return false;
    }
    size_t off = 0;
    while (off < payload.size()) {
        ssize_t n = ::write(fd, payload.data() + off, payload.size() - off);
        if (n <= 0) {
            if (errno == EINTR) continue;
            ::close(fd);
            return false;
        }
        off += static_cast<size_t>(n);
    }
    ::close(fd);
    return true;
}

bool SingleInstance::Poll(std::string& payload) {
    if (fd_ < 0) return false;
    int conn = ::accept4(fd_, nullptr, nullptr, SOCK_CLOEXEC);
    if (conn < 0) return false; // EAGAIN: nothing pending
    // Bounded wait for the payload so a peer that connected but never wrote
    // cannot block the caller.
    pollfd pfd{conn, POLLIN, 0};
    if (::poll(&pfd, 1, 100) <= 0) {
        ::close(conn);
        return false;
    }
    char buf[65536];
    ssize_t n = ::read(conn, buf, sizeof(buf));
    ::close(conn);
    if (n <= 0) return false;
    payload.assign(buf, static_cast<size_t>(n));
    return true;
}

} // namespace svsi
