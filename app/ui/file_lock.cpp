#include "file_lock.h"

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>

#include <filesystem>
#else
#include <fcntl.h>
#include <sys/file.h>
#include <unistd.h>

#include <cerrno>
#endif

namespace tp {
namespace ui {

#ifdef _WIN32

bool FileLock::take(const std::string& path) {
  release();
  // Shared with nobody: a second open fails while this one lives.
  const HANDLE h = CreateFileW(std::filesystem::path(path).c_str(), GENERIC_WRITE, 0, nullptr, OPEN_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (h == INVALID_HANDLE_VALUE) return GetLastError() != ERROR_SHARING_VIOLATION;
  handle_ = reinterpret_cast<intptr_t>(h);
  return true;
}

void FileLock::release() {
  if (handle_ != -1) CloseHandle(reinterpret_cast<HANDLE>(handle_));
  handle_ = -1;
}

#else

bool FileLock::take(const std::string& path) {
  release();
  const int fd = ::open(path.c_str(), O_RDWR | O_CREAT | O_CLOEXEC, 0600);
  if (fd < 0) return true;
  if (::flock(fd, LOCK_EX | LOCK_NB) != 0 && errno == EWOULDBLOCK) {
    ::close(fd);
    return false;
  }
  handle_ = fd;
  return true;
}

void FileLock::release() {
  if (handle_ != -1) ::close((int)handle_);
  handle_ = -1;
}

#endif

}  // namespace ui
}  // namespace tp
