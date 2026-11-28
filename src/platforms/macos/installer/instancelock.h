// SPDX-License-Identifier: MIT
#pragma once
#include <cerrno>
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

// Keep the descriptor for the lifetime of the GUI. Leave the file in place so
// simultaneous launches always lock the same inode, even after a forced quit.
inline int lockInstallerInstance(const char *path) {
    int fd = open(path, O_RDWR | O_CREAT | O_NOFOLLOW | O_CLOEXEC, 0600);
    if (fd >= 0 && flock(fd, LOCK_EX | LOCK_NB) < 0) {
        const int error = errno;
        close(fd);
        errno = error;
        return -1;
    }
    return fd;
}
