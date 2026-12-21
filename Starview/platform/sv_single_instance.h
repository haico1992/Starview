// ============================================================================
// sv_single_instance.h — Phase 1: single-instance IPC (replaces FindWindow +
// WM_COPYDATA on Windows). Uses an abstract AF_UNIX socket so no filesystem
// cleanup is needed and it survives crashes.
// ============================================================================
#pragma once
#include <string>

namespace svsi {

class SingleInstance {
public:
    SingleInstance() = default;
    ~SingleInstance();
    SingleInstance(const SingleInstance&) = delete;
    SingleInstance& operator=(const SingleInstance&) = delete;

    // Bind the listening socket for `name`. Returns false when another
    // instance already owns the name (this process is then a secondary).
    bool Listen(const std::string& name);

    // Send a payload to the running instance of `name`.
    // Returns true when the payload was delivered.
    static bool Send(const std::string& name, const std::string& payload);

    // Non-blocking: read one pending payload. Returns true when one was read.
    bool Poll(std::string& payload);

    bool IsPrimary() const { return fd_ >= 0; }

private:
    int fd_ = -1;
};

} // namespace svsi
