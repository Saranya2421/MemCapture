/*
* If not stated otherwise in this file or this component's LICENSE file the
* following copyright and licenses apply:
*
* Copyright 2023 Sky UK
*
* Licensed under the Apache License, Version 2.0 (the "License");
* you may not use this file except in compliance with the License.
* You may obtain a copy of the License at
*
* http://www.apache.org/licenses/LICENSE-2.0
*
* Unless required by applicable law or agreed to in writing, software
* distributed under the License is distributed on an "AS IS" BASIS,
* WITHOUT WARRANTIES OR CONDITIONS OF ANY KIND, either express or implied.
* See the License for the specific language governing permissions and
* limitations under the License.
*/

#pragma once

#include <filesystem>
#include <fcntl.h>
#include <nlohmann/json.hpp>
#include <stdexcept>
#include <string>
#include <sys/stat.h>
#include <unistd.h>
#include <utility>

namespace groups_file {

constexpr size_t maxFileSize = 1024 * 1024;

class ScopedFileDescriptor
{
public:
    explicit ScopedFileDescriptor(const int fd) : fd_(fd) {}
    ~ScopedFileDescriptor() { if (fd_ >= 0) close(fd_); }
    int get() const { return fd_; }

    ScopedFileDescriptor(const ScopedFileDescriptor &) = delete;
    ScopedFileDescriptor &operator=(const ScopedFileDescriptor &) = delete;

    ScopedFileDescriptor(ScopedFileDescriptor &&other) noexcept : fd_(other.fd_)
    {
        other.fd_ = -1;
    }

    ScopedFileDescriptor &operator=(ScopedFileDescriptor &&other) noexcept
    {
        if (this != &other) {
            if (fd_ >= 0) {
                close(fd_);
            }
            fd_ = other.fd_;
            other.fd_ = -1;
        }
        return *this;
    }

private:
    int fd_;
};

inline int openRootFileWithoutSymlinks(const std::filesystem::path &path)
{
    if (!path.is_absolute() || path.filename().empty()) {
        return -1;
    }

    ScopedFileDescriptor current(open("/", O_RDONLY | O_DIRECTORY | O_CLOEXEC));
    if (current.get() < 0) {
        return -1;
    }

    auto component = path.begin();
    if (component == path.end()) {
        return -1;
    }
    ++component;

    for (; component != path.end(); ++component) {
        const std::string name = component->string();
        auto next = component;
        ++next;

        if (next == path.end()) {
            return openat(current.get(), name.c_str(),
                          O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
        }

        const int directoryFd =
            openat(current.get(), name.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC | O_NOFOLLOW);
        if (directoryFd < 0) {
            return -1;
        }
        ScopedFileDescriptor directory(directoryFd);

        current = std::move(directory);
    }
    return -1;
}

inline bool isTrustedRegularFile(const struct stat &fileInfo, bool runningAsRoot)
{
    return S_ISREG(fileInfo.st_mode) &&
           (!runningAsRoot || (fileInfo.st_uid == 0 && (fileInfo.st_mode & (S_IWGRP | S_IWOTH)) == 0));
}

inline nlohmann::json read(const std::filesystem::path &path, bool runningAsRoot)
{
    const int fd = runningAsRoot
                       ? openRootFileWithoutSymlinks(path)
                       : open(path.c_str(), O_RDONLY | O_CLOEXEC | O_NOFOLLOW | O_NONBLOCK);
    if (fd < 0) {
        throw std::runtime_error(runningAsRoot
                                     ? "unable to open groups file without following symlinks; an absolute path is required"
                                     : "unable to open groups file");
    }
    const ScopedFileDescriptor file(fd);

    struct stat fileInfo {};
    if (fstat(file.get(), &fileInfo) != 0 || !isTrustedRegularFile(fileInfo, runningAsRoot)) {
        throw std::runtime_error("groups file is not a trusted regular file");
    }

    std::string contents;
    char buffer[4096];
    while (true) {
        const ssize_t bytesRead = ::read(file.get(), buffer, sizeof(buffer));
        if (bytesRead < 0) {
            throw std::runtime_error("unable to read groups file");
        }
        if (bytesRead == 0) {
            break;
        }
        const size_t count = static_cast<size_t>(bytesRead);
        if (count > maxFileSize - contents.size()) {
            throw std::runtime_error("groups file exceeds size limit");
        }
        contents.append(buffer, count);
    }

    return nlohmann::json::parse(contents);
}

} // namespace groups_file
