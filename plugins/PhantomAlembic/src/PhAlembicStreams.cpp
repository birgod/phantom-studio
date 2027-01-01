#include "PhAlembicStreams.hpp"

#include "os/PhFilePath.hpp"

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <cstdio>
#include <fstream>

#include <windows.h>
#include <fcntl.h>
#include <io.h>

struct PhAlembicStreams::Stream {
  struct Close {
    void operator()(std::FILE *file) const { std::fclose(file); }
  };
  std::unique_ptr<std::FILE, Close> file;
  std::ifstream stream; // does not close it

  explicit Stream(std::FILE *opened) : file(opened), stream(opened) {}
};

bool PhAlembicStreams::areNeeded() { return true; }

bool PhAlembicStreams::open(const std::string &filepath, std::size_t count) {
  _streams.clear();
  const std::filesystem::path path = PhFilePath::fromUtf8(filepath);
  while (_streams.size() < count) {
    const HANDLE handle =
        CreateFileW(path.c_str(), GENERIC_READ,
                    FILE_SHARE_READ | FILE_SHARE_WRITE | FILE_SHARE_DELETE,
                    nullptr, OPEN_EXISTING, FILE_ATTRIBUTE_NORMAL, nullptr);
    if (handle == INVALID_HANDLE_VALUE)
      return false;
    // Each has what it is made of from here on.
    const int number = _open_osfhandle(reinterpret_cast<intptr_t>(handle),
                                       _O_RDONLY | _O_BINARY);
    if (number < 0) {
      CloseHandle(handle);
      return false;
    }
    std::FILE *file = _fdopen(number, "rb");
    if (!file) {
      _close(number);
      return false;
    }
    _streams.push_back(std::make_unique<Stream>(file));
  }
  return true;
}

std::vector<std::istream *> PhAlembicStreams::streams() const {
  std::vector<std::istream *> streams;
  for (const auto &each : _streams)
    streams.push_back(&each->stream);
  return streams;
}

#else

struct PhAlembicStreams::Stream {};

bool PhAlembicStreams::areNeeded() { return false; }
bool PhAlembicStreams::open(const std::string &, std::size_t) { return false; }
std::vector<std::istream *> PhAlembicStreams::streams() const { return {}; }

#endif

PhAlembicStreams::PhAlembicStreams() = default;
PhAlembicStreams::~PhAlembicStreams() = default;
