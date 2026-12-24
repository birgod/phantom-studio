#include "os/PhAtomicFile.hpp"

#include "os/PhFilePath.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <thread>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>
#include <cstdio>

#include <fcntl.h>
#include <unistd.h>
#endif

namespace fs = std::filesystem;

namespace {

// Unique within the process: two threads saving one file each write their own.
fs::path temporaryFor(const fs::path &target) {
  static std::atomic<unsigned> counter{0};
#ifdef _WIN32
  const unsigned long pid = GetCurrentProcessId();
#else
  const unsigned long pid = static_cast<unsigned long>(getpid());
#endif
  fs::path temporary = target;
  temporary += ".tmp-" + std::to_string(pid) + "-" +
               std::to_string(counter.fetch_add(1));
  return temporary;
}

std::string withPlatformLineEnds(std::string_view data) {
#ifdef _WIN32
  std::string out;
  out.reserve(data.size() + data.size() / 32);
  for (char c : data) {
    if (c == '\n')
      out.push_back('\r');
    out.push_back(c);
  }
  return out;
#else
  return std::string(data);
#endif
}

#ifdef _WIN32

bool writeAndFlush(const fs::path &file, std::string_view data) {
  HANDLE handle = CreateFileW(file.c_str(), GENERIC_WRITE, 0, nullptr,
                              CREATE_ALWAYS, FILE_ATTRIBUTE_NORMAL, nullptr);
  if (handle == INVALID_HANDLE_VALUE)
    return false;
  bool ok = true;
  size_t written = 0;
  while (ok && written < data.size()) {
    const DWORD chunk =
        static_cast<DWORD>(std::min<size_t>(data.size() - written, 1u << 30));
    DWORD done = 0;
    ok = WriteFile(handle, data.data() + written, chunk, &done, nullptr) &&
         done > 0;
    written += done;
  }
  ok = ok && FlushFileBuffers(handle);
  CloseHandle(handle);
  return ok;
}

bool replace(const fs::path &from, const fs::path &to) {
  // A scanner or an indexer briefly holding the target refuses the move; it
  // lets go within moments.
  for (int attempt = 0; attempt < 10; ++attempt) {
    if (MoveFileExW(from.c_str(), to.c_str(),
                    MOVEFILE_REPLACE_EXISTING | MOVEFILE_WRITE_THROUGH))
      return true;
    const DWORD error = GetLastError();
    if (error != ERROR_ACCESS_DENIED && error != ERROR_SHARING_VIOLATION)
      return false;
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  }
  return false;
}

#else

bool writeAndFlush(const fs::path &file, std::string_view data) {
  const int fd =
      ::open(file.c_str(), O_WRONLY | O_CREAT | O_TRUNC | O_CLOEXEC, 0666);
  if (fd < 0)
    return false;
  bool ok = true;
  size_t written = 0;
  while (ok && written < data.size()) {
    const ssize_t done =
        ::write(fd, data.data() + written, data.size() - written);
    if (done < 0) {
      if (errno == EINTR)
        continue;
      ok = false;
    } else {
      written += static_cast<size_t>(done);
    }
  }
  ok = ok && ::fsync(fd) == 0;
  ok = ::close(fd) == 0 && ok;
  return ok;
}

bool replace(const fs::path &from, const fs::path &to) {
  if (std::rename(from.c_str(), to.c_str()) != 0)
    return false;
  // The rename is an entry in the directory: flushed with it, or a power cut
  // can bring back the old name.
  const fs::path parent = to.has_parent_path() ? to.parent_path() : ".";
  const int dir = ::open(parent.c_str(), O_RDONLY | O_DIRECTORY | O_CLOEXEC);
  if (dir >= 0) {
    ::fsync(dir);
    ::close(dir);
  }
  return true;
}

#endif

} // namespace

bool phWriteFileAtomically(const std::string &path, std::string_view data,
                           bool text) {
  const fs::path target = PhFilePath::resolveForWriting(path);
  std::error_code ec;
  if (target.has_parent_path())
    fs::create_directories(target.parent_path(), ec);

  const fs::path temporary = temporaryFor(target);
  const bool ok = text ? writeAndFlush(temporary, withPlatformLineEnds(data))
                       : writeAndFlush(temporary, data);
  if (ok && replace(temporary, target))
    return true;
  fs::remove(temporary, ec);
  return false;
}
