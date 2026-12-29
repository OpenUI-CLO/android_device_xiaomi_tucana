// Copyright (C) 2026 The OpenUI Project
//
// Licensed under the Apache License, Version 2.0 (the "License");
// you may not use this file except in compliance with the License.
// You may obtain a copy of the License at
//
//      http://www.apache.org/licenses/LICENSE-2.0
//
// Unless required by applicable law or agreed to in writing, software
// distributed under the License is distributed on an "AS IS" BASIS,
// WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
// See the License for the specific language governing permissions and
// limitations under the License.

#pragma once

#include <errno.h>
#include <fcntl.h>
#include <stdio.h>
#include <unistd.h>

#include <cstddef>
#include <string>

namespace openui {

// Replaces a file so that a power cut or a full disk leaves either the old or the new content.
// Returns 0 or -errno.
inline int writeFileAtomic(const std::string& path, const void* data, size_t len) {
    const std::string tmpPath = path + ".tmp";
    const int fd = ::open(tmpPath.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0600);
    if (fd < 0) return -errno;

    int rc = 0;
    const char* p = static_cast<const char*>(data);
    while (len > 0) {
        const ssize_t n = ::write(fd, p, len);
        if (n < 0) {
            if (errno == EINTR) continue;
            rc = -errno;
            break;
        }
        p += n;
        len -= static_cast<size_t>(n);
    }
    if (rc == 0 && ::fsync(fd) != 0) rc = -errno;
    if (::close(fd) != 0 && rc == 0) rc = -errno;
    if (rc == 0 && ::rename(tmpPath.c_str(), path.c_str()) != 0) rc = -errno;
    if (rc != 0) {
        ::unlink(tmpPath.c_str());
        return rc;
    }

    // The new content is in place; syncing the directory only makes the rename durable.
    const size_t slash = path.rfind('/');
    const std::string dir = slash == std::string::npos ? "." : path.substr(0, slash + 1);
    const int dirFd = ::open(dir.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
    if (dirFd >= 0) {
        (void)::fsync(dirFd);
        ::close(dirFd);
    }
    return 0;
}

}  // namespace openui
