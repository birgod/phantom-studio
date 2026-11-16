#include "os/PhSharedMemory.hpp"

#include <atomic>
#include <cctype>
#include <cstring>
#include <string>

#ifdef _WIN32
#ifndef NOMINMAX
#define NOMINMAX
#endif
#include <windows.h>
#else
#include <cerrno>

#include <fcntl.h>
#include <sys/mman.h>
#include <sys/stat.h>
#include <unistd.h>
#endif

namespace {

constexpr char kMagic[4] = {'P', 'H', 'S', 'M'};
constexpr uint32_t kVersion = 1;
constexpr size_t kSequenceAt = 8;
constexpr size_t kLengthAt = 16;
constexpr size_t kTimeAt = 24;

bool validName(std::string_view name) {
  if (name.empty() || name.size() > 200)
    return false;
  for (const char c : name)
    if (!(std::isalnum(static_cast<unsigned char>(c)) || c == '-' || c == '_' ||
          c == '.'))
      return false;
  return true;
}

void say(std::string *error, std::string why) {
  if (error)
    *error = std::move(why);
}

std::atomic_ref<uint64_t> sequenceOf(uint8_t *data) {
  return std::atomic_ref<uint64_t>(
      *reinterpret_cast<uint64_t *>(data + kSequenceAt));
}

} // namespace

struct PhSharedMemory::Impl {
  std::string name;
  uint8_t *data = nullptr;
  size_t size = 0;
  bool madeHere = false;
#ifdef _WIN32
  HANDLE mapping = nullptr;
#endif

  ~Impl() {
#ifdef _WIN32
    if (data)
      UnmapViewOfFile(data);
    if (mapping)
      CloseHandle(mapping);
#else
    if (data)
      munmap(data, size);
    if (madeHere)
      shm_unlink(("/" + name).c_str());
#endif
  }
};

PhSharedMemory::PhSharedMemory() : _impl(std::make_unique<Impl>()) {}
PhSharedMemory::~PhSharedMemory() = default;

uint8_t *PhSharedMemory::data() const { return _impl->data; }
size_t PhSharedMemory::size() const { return _impl->size; }
const std::string &PhSharedMemory::name() const { return _impl->name; }
bool PhSharedMemory::madeHere() const { return _impl->madeHere; }

#ifdef _WIN32

namespace {

std::wstring windowsName(std::string_view name) {
  std::wstring out = L"Local\\";
  for (const char c : name)
    out.push_back(static_cast<wchar_t>(c));
  return out;
}

size_t viewSize(void *view) {
  MEMORY_BASIC_INFORMATION info{};
  if (!VirtualQuery(view, &info, sizeof info))
    return 0;
  return info.RegionSize;
}

} // namespace

std::unique_ptr<PhSharedMemory>
PhSharedMemory::create(std::string_view name, size_t size, std::string *error) {
  if (!validName(name)) {
    say(error, "A name is letters, digits, - _ and .");
    return nullptr;
  }
  if (size == 0) {
    say(error, "A block of no bytes");
    return nullptr;
  }
  std::unique_ptr<PhSharedMemory> memory(new PhSharedMemory());
  const uint64_t wanted = size;
  memory->_impl->mapping =
      CreateFileMappingW(INVALID_HANDLE_VALUE, nullptr, PAGE_READWRITE,
                         static_cast<DWORD>(wanted >> 32),
                         static_cast<DWORD>(wanted), windowsName(name).c_str());
  if (!memory->_impl->mapping) {
    say(error,
        "Cannot make the block (" + std::to_string(GetLastError()) + ")");
    return nullptr;
  }
  const bool existed = GetLastError() == ERROR_ALREADY_EXISTS;
  memory->_impl->data = static_cast<uint8_t *>(
      MapViewOfFile(memory->_impl->mapping, FILE_MAP_ALL_ACCESS, 0, 0, 0));
  if (!memory->_impl->data) {
    say(error, "Cannot map the block (" + std::to_string(GetLastError()) + ")");
    return nullptr;
  }
  memory->_impl->size = existed ? viewSize(memory->_impl->data) : size;
  if (memory->_impl->size < size) {
    say(error, "There is a smaller block by that name already");
    return nullptr;
  }
  memory->_impl->name = std::string(name);
  memory->_impl->madeHere = !existed;
  return memory;
}

std::unique_ptr<PhSharedMemory> PhSharedMemory::open(std::string_view name,
                                                     std::string *error) {
  if (!validName(name)) {
    say(error, "A name is letters, digits, - _ and .");
    return nullptr;
  }
  std::unique_ptr<PhSharedMemory> memory(new PhSharedMemory());
  memory->_impl->mapping =
      OpenFileMappingW(FILE_MAP_ALL_ACCESS, FALSE, windowsName(name).c_str());
  if (!memory->_impl->mapping) {
    say(error, "There is no block by that name");
    return nullptr;
  }
  memory->_impl->data = static_cast<uint8_t *>(
      MapViewOfFile(memory->_impl->mapping, FILE_MAP_ALL_ACCESS, 0, 0, 0));
  if (!memory->_impl->data) {
    say(error, "Cannot map the block (" + std::to_string(GetLastError()) + ")");
    return nullptr;
  }
  memory->_impl->size = viewSize(memory->_impl->data);
  memory->_impl->name = std::string(name);
  return memory;
}

#else

std::unique_ptr<PhSharedMemory>
PhSharedMemory::create(std::string_view name, size_t size, std::string *error) {
  if (!validName(name)) {
    say(error, "A name is letters, digits, - _ and .");
    return nullptr;
  }
  if (size == 0) {
    say(error, "A block of no bytes");
    return nullptr;
  }
  const std::string path = "/" + std::string(name);
  bool made = true;
  int fd = shm_open(path.c_str(), O_CREAT | O_EXCL | O_RDWR, 0666);
  if (fd < 0 && errno == EEXIST) {
    made = false;
    fd = shm_open(path.c_str(), O_RDWR, 0666);
  }
  if (fd < 0) {
    say(error, std::string("Cannot make the block: ") + std::strerror(errno));
    return nullptr;
  }
  std::unique_ptr<PhSharedMemory> memory(new PhSharedMemory());
  memory->_impl->name = std::string(name);
  // Removed again by whoever made it, from here on, whatever goes wrong.
  memory->_impl->madeHere = made;
  size_t length = size;
  if (made) {
    if (ftruncate(fd, static_cast<off_t>(size)) != 0) {
      say(error, std::string("Cannot size the block: ") + std::strerror(errno));
      close(fd);
      return nullptr;
    }
  } else {
    struct stat info{};
    fstat(fd, &info);
    length = static_cast<size_t>(info.st_size);
    if (length < size) {
      say(error, "There is a smaller block by that name already");
      close(fd);
      return nullptr;
    }
  }
  void *data = mmap(nullptr, length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  close(fd);
  if (data == MAP_FAILED) {
    say(error, std::string("Cannot map the block: ") + std::strerror(errno));
    return nullptr;
  }
  memory->_impl->data = static_cast<uint8_t *>(data);
  memory->_impl->size = length;
  return memory;
}

std::unique_ptr<PhSharedMemory> PhSharedMemory::open(std::string_view name,
                                                     std::string *error) {
  if (!validName(name)) {
    say(error, "A name is letters, digits, - _ and .");
    return nullptr;
  }
  const int fd = shm_open(("/" + std::string(name)).c_str(), O_RDWR, 0666);
  if (fd < 0) {
    say(error, "There is no block by that name");
    return nullptr;
  }
  struct stat info{};
  fstat(fd, &info);
  const size_t length = static_cast<size_t>(info.st_size);
  if (length == 0) {
    close(fd);
    say(error, "The block by that name is empty");
    return nullptr;
  }
  void *data = mmap(nullptr, length, PROT_READ | PROT_WRITE, MAP_SHARED, fd, 0);
  close(fd);
  if (data == MAP_FAILED) {
    say(error, std::string("Cannot map the block: ") + std::strerror(errno));
    return nullptr;
  }
  std::unique_ptr<PhSharedMemory> memory(new PhSharedMemory());
  memory->_impl->name = std::string(name);
  memory->_impl->data = static_cast<uint8_t *>(data);
  memory->_impl->size = length;
  return memory;
}

#endif

bool PhSharedMemory::writeMessage(std::string_view bytes, int64_t timeNs) {
  uint8_t *data = _impl->data;
  if (!data || _impl->size < kHeaderSize ||
      bytes.size() > _impl->size - kHeaderSize)
    return false;
  std::memcpy(data, kMagic, 4);
  std::memcpy(data + 4, &kVersion, 4);
  auto sequence = sequenceOf(data);
  // Odd while it is written (one left odd by a writer that stopped halfway
  // stays odd, and the next even one ends it).
  const uint64_t writing = sequence.load(std::memory_order_relaxed) | 1;
  sequence.store(writing, std::memory_order_relaxed);
  std::atomic_thread_fence(std::memory_order_release);
  const uint64_t length = bytes.size();
  std::memcpy(data + kLengthAt, &length, 8);
  std::memcpy(data + kTimeAt, &timeNs, 8);
  std::memcpy(data + kHeaderSize, bytes.data(), bytes.size());
  sequence.store(writing + 1, std::memory_order_release);
  return true;
}

std::optional<PhSharedMemory::Message>
PhSharedMemory::readMessage(uint64_t after) const {
  uint8_t *data = _impl->data;
  if (!data || _impl->size < kHeaderSize || std::memcmp(data, kMagic, 4) != 0)
    return std::nullopt;
  uint32_t version = 0;
  std::memcpy(&version, data + 4, 4);
  if (version != kVersion)
    return std::nullopt;
  auto sequence = sequenceOf(data);
  // A writer is quick; a few tries catch it between two messages.
  for (int attempt = 0; attempt < 8; ++attempt) {
    const uint64_t before = sequence.load(std::memory_order_acquire);
    if (before == 0 || before == after)
      return std::nullopt;
    if (before & 1)
      continue;
    Message message;
    message.sequence = before;
    uint64_t length = 0;
    std::memcpy(&length, data + kLengthAt, 8);
    std::memcpy(&message.timeNs, data + kTimeAt, 8);
    if (length > _impl->size - kHeaderSize)
      continue;
    message.bytes.assign(reinterpret_cast<const char *>(data + kHeaderSize),
                         static_cast<size_t>(length));
    std::atomic_thread_fence(std::memory_order_acquire);
    if (sequence.load(std::memory_order_relaxed) == before)
      return message;
  }
  return std::nullopt;
}
