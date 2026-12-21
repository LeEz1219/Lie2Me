#pragma once
#include "util.hpp"
#ifdef LIE2ME_QT
#include <QLockFile>
#else
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>
#endif

namespace sl {
// One window per profile. Each holds its practice examples in memory, so a
// second one would overwrite whatever the first had saved. The system drops
// the lock when a process ends, including after a crash.
class InstanceLock {
#ifdef LIE2ME_QT
    std::unique_ptr<QLockFile> lock;
#else
    int fd = -1;
#endif
    bool locked = false;

  public:
    InstanceLock() = default;
    explicit InstanceLock(const fs::path &file) {
        std::error_code ec;
        fs::create_directories(file.parent_path(), ec);
        bool taken = false;
#ifdef LIE2ME_QT
#ifdef _WIN32
        lock = std::make_unique<QLockFile>(QString::fromStdWString(file.native()));
#else
        lock = std::make_unique<QLockFile>(QString::fromStdString(file.native()));
#endif
        lock->setStaleLockTime(0); // Only a dead owner frees it, however long it runs.
        locked = lock->tryLock(0);
        taken = !locked && lock->error() == QLockFile::LockFailedError;
#else
        fd = open(file.c_str(), O_RDWR | O_CREAT | O_CLOEXEC | O_NOFOLLOW, 0600);
        locked = fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) == 0;
        taken = fd >= 0 && !locked && errno == EWOULDBLOCK;
        if (fd >= 0 && !locked) {
            close(fd);
            fd = -1;
        }
#endif
        if (taken)
            throw runtime_error("Lie2Me is already open. Use the window you have, or close it first.");
    }
    ~InstanceLock() {
#ifndef LIE2ME_QT
        if (fd >= 0)
            close(fd);
#endif
    }
    InstanceLock(const InstanceLock &) = delete;
    InstanceLock &operator=(const InstanceLock &) = delete;
    // False on a file system without locks. The app still works there.
    bool held() const { return locked; }
};
} // namespace sl
