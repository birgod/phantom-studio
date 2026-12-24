#include "os/PhFilePack.hpp"

#include "core/PhString.hpp"
#include "os/PhFilePath.hpp"

#include <algorithm>
#include <array>
#include <cstring>
#include <format>
#include <fstream>
#include <functional>
#include <limits>
#include <map>
#include <mutex>
#include <set>
#include <unordered_map>

#include <zstd.h>

namespace fs = std::filesystem;

// The file: a header, the chunks one after another, then the index of them,
// compressed. Numbers are little endian.
//
//   header   "PHPACK" and the version (8 bytes), where the index is (8), its
//            size there (8) and unpacked (8)
//   index    how many files (4), then of each: the length of its name (4), the
//            name, its size (8), where its chunks begin (8), and what each of
//            them takes there (4)
//
// A chunk that takes as much as it holds is stored as it is.
namespace {

constexpr std::array<char, 8> kMagic{'P', 'H', 'P', 'A', 'C', 'K', '0', '1'};
constexpr size_t kHeaderSize = 32;
constexpr size_t kChunk = 256 * 1024;
constexpr int kLevel = 6;
// More than any index is; what a damaged file claims is not to fill the memory.
constexpr uint64_t kLargestIndex = uint64_t(1) << 30;

struct Entry {
  std::string name;
  uint64_t size = 0;
  uint64_t offset = 0;
  std::vector<uint32_t> stored;
};

uint64_t chunksOf(uint64_t size) { return (size + kChunk - 1) / kChunk; }

size_t chunkSize(uint64_t size, uint64_t chunk) {
  return static_cast<size_t>(std::min<uint64_t>(kChunk, size - chunk * kChunk));
}

template <typename T> void append(std::string &out, T value) {
  for (size_t i = 0; i < sizeof(T); ++i)
    out.push_back(static_cast<char>((value >> (8 * i)) & 0xff));
}

// Reads what append() wrote, and nothing past the end.
struct Cursor {
  std::string_view rest;
  bool fine = true;

  std::string_view take(size_t count) {
    if (count > rest.size()) {
      fine = false;
      rest = {};
      return {};
    }
    const std::string_view taken = rest.substr(0, count);
    rest.remove_prefix(count);
    return taken;
  }
  template <typename T> T number() {
    T value = 0;
    const std::string_view bytes = take(sizeof(T));
    for (size_t i = 0; i < bytes.size(); ++i)
      value |= static_cast<T>(static_cast<unsigned char>(bytes[i])) << (8 * i);
    return value;
  }
};

// A name as it is looked for.
std::string keyOf(std::string_view name) {
#if defined(PH_PLATFORM_LINUX)
  return std::string(name);
#else
  return PhString::toLower(std::string(name));
#endif
}

// Relative, and never out of the pack.
bool isSound(const std::string &name) {
  if (name.empty() || name.front() == '/' || name.back() == '/' ||
      name.find('\\') != std::string::npos ||
      name.find(':') != std::string::npos)
    return false;
  size_t start = 0;
  while (start <= name.size()) {
    const size_t end = std::min(name.find('/', start), name.size());
    const std::string_view part =
        std::string_view(name).substr(start, end - start);
    if (part.empty() || part == "." || part == "..")
      return false;
    start = end + 1;
  }
  return true;
}

} // namespace

struct PhFilePack::Impl {
  std::vector<Entry> entries;
  std::unordered_map<std::string, size_t> byKey;
  std::set<std::string> folders;
  mutable std::mutex mutex;
  mutable std::ifstream file;

  const Entry *find(std::string_view name) const {
    const auto it = byKey.find(keyOf(name));
    return it == byKey.end() ? nullptr : &entries[it->second];
  }
};

PhFilePack::PhFilePack(std::unique_ptr<Impl> impl) : _impl(std::move(impl)) {}
PhFilePack::~PhFilePack() = default;

std::shared_ptr<const PhFilePack> PhFilePack::open(const fs::path &file,
                                                   std::string *error) {
  const auto fail = [&](const char *why) {
    if (error)
      *error = std::format("{} {}", PhFilePath::toUtf8(file.filename()), why);
    return nullptr;
  };
  auto impl = std::make_unique<Impl>();
  impl->file.open(file, std::ios::binary);
  std::error_code failed;
  const uint64_t length = fs::file_size(file, failed);
  if (!impl->file || failed)
    return fail("could not be opened");

  std::string header(kHeaderSize, '\0');
  if (!impl->file.read(header.data(), kHeaderSize) ||
      std::memcmp(header.data(), kMagic.data(), kMagic.size()) != 0)
    return fail("is not a pack this program reads");
  Cursor numbers{std::string_view(header).substr(kMagic.size())};
  const auto indexAt = numbers.number<uint64_t>();
  const auto indexStored = numbers.number<uint64_t>();
  const auto indexSize = numbers.number<uint64_t>();
  if (indexAt < kHeaderSize || indexAt > length ||
      indexStored != length - indexAt || indexSize > kLargestIndex)
    return fail("is damaged");
  std::string stored(static_cast<size_t>(indexStored), '\0');
  std::string index(static_cast<size_t>(indexSize), '\0');
  impl->file.seekg(static_cast<std::streamoff>(indexAt));
  if (!impl->file.read(stored.data(),
                       static_cast<std::streamsize>(stored.size())) ||
      ZSTD_decompress(index.data(), index.size(), stored.data(),
                      stored.size()) != index.size())
    return fail("is damaged");

  Cursor in{index};
  const auto count = in.number<uint32_t>();
  for (uint32_t i = 0; i < count && in.fine; ++i) {
    Entry entry;
    entry.name = in.take(in.number<uint32_t>());
    entry.size = in.number<uint64_t>();
    entry.offset = in.number<uint64_t>();
    const uint64_t chunks = chunksOf(entry.size);
    // Before the numbers of them are kept: they are all in the index.
    if (!in.fine || !isSound(entry.name) || entry.size > length * 100'000 ||
        chunks > in.rest.size() / sizeof(uint32_t))
      return fail("is damaged");
    uint64_t taken = 0;
    for (uint64_t chunk = 0; chunk < chunks; ++chunk) {
      entry.stored.push_back(in.number<uint32_t>());
      if (entry.stored.back() > chunkSize(entry.size, chunk))
        return fail("is damaged");
      taken += entry.stored.back();
    }
    if (entry.offset < kHeaderSize || entry.offset > indexAt ||
        taken > indexAt - entry.offset)
      return fail("is damaged");
    const std::string key = keyOf(entry.name);
    impl->byKey.emplace(key, impl->entries.size());
    for (size_t slash = key.find('/'); slash != std::string::npos;
         slash = key.find('/', slash + 1))
      impl->folders.insert(key.substr(0, slash));
    impl->entries.push_back(std::move(entry));
  }
  if (!in.fine || !in.rest.empty())
    return fail("is damaged");
  return std::shared_ptr<const PhFilePack>(new PhFilePack(std::move(impl)));
}

bool PhFilePack::has(std::string_view name) const {
  return _impl->find(name) != nullptr;
}

bool PhFilePack::isFolder(std::string_view name) const {
  return name.empty() || _impl->folders.contains(keyOf(name));
}

uint64_t PhFilePack::size(std::string_view name) const {
  const Entry *entry = _impl->find(name);
  return entry ? entry->size : 0;
}

std::optional<std::vector<uint8_t>>
PhFilePack::read(std::string_view name) const {
  const Entry *entry = _impl->find(name);
  if (!entry)
    return std::nullopt;
  size_t taken = 0;
  for (const uint32_t size : entry->stored)
    taken += size;
  std::vector<uint8_t> stored(taken);
  {
    std::lock_guard lock(_impl->mutex);
    _impl->file.clear();
    _impl->file.seekg(static_cast<std::streamoff>(entry->offset));
    if (taken > 0 &&
        !_impl->file.read(reinterpret_cast<char *>(stored.data()),
                          static_cast<std::streamsize>(stored.size())))
      return std::nullopt;
  }
  std::vector<uint8_t> out(static_cast<size_t>(entry->size));
  const uint8_t *from = stored.data();
  for (size_t chunk = 0; chunk < entry->stored.size(); ++chunk) {
    uint8_t *to = out.data() + chunk * kChunk;
    const size_t size = chunkSize(entry->size, chunk);
    const size_t held = entry->stored[chunk];
    if (held == size)
      std::memcpy(to, from, size);
    else if (ZSTD_decompress(to, size, from, held) != size)
      return std::nullopt;
    from += held;
  }
  return out;
}

std::vector<std::string> PhFilePack::files() const {
  std::vector<std::string> names;
  names.reserve(_impl->entries.size());
  for (const Entry &entry : _impl->entries)
    names.push_back(entry.name);
  std::ranges::sort(names);
  return names;
}

struct PhFilePackWriter::Impl {
  fs::path target;
  fs::path partial;
  std::ofstream out;
  uint64_t at = kHeaderSize;
  std::map<std::string, Entry> entries; // by key
  std::string error;
  bool finished = false;
  std::unique_ptr<ZSTD_CCtx, decltype(&ZSTD_freeCCtx)> context{
      ZSTD_createCCtx(), &ZSTD_freeCCtx};

  bool fail(std::string why) {
    if (error.empty())
      error = std::move(why);
    return false;
  }

  // `next` fills the buffer given with the bytes that follow, and is false
  // when it cannot.
  bool add(const std::string &name, uint64_t size,
           const std::function<bool(uint8_t *, size_t)> &next) {
    if (!error.empty())
      return false;
    if (!isSound(name))
      return fail(std::format("'{}' is no name for a file in a pack", name));
    Entry entry{.name = name, .size = size, .offset = at};
    std::vector<uint8_t> raw(kChunk);
    std::vector<uint8_t> packed(ZSTD_compressBound(kChunk));
    for (uint64_t chunk = 0; chunk < chunksOf(size); ++chunk) {
      const size_t count = chunkSize(size, chunk);
      if (!next(raw.data(), count))
        return fail(std::format("{} could not be read", name));
      const size_t made = ZSTD_compress2(context.get(), packed.data(),
                                         packed.size(), raw.data(), count);
      const bool smaller = !ZSTD_isError(made) && made < count;
      const size_t held = smaller ? made : count;
      out.write(
          reinterpret_cast<const char *>(smaller ? packed.data() : raw.data()),
          static_cast<std::streamsize>(held));
      entry.stored.push_back(static_cast<uint32_t>(held));
      at += held;
    }
    if (!out)
      return fail("the pack could not be written");
    if (!entries.emplace(keyOf(name), std::move(entry)).second)
      return fail(std::format("{} is there twice", name));
    return true;
  }
};

PhFilePackWriter::PhFilePackWriter(fs::path file)
    : _impl(std::make_unique<Impl>()) {
  _impl->target = std::move(file);
  _impl->partial = _impl->target;
  _impl->partial += ".partial";
  // The sum finds a chunk that is damaged and unpacks all the same.
  ZSTD_CCtx_setParameter(_impl->context.get(), ZSTD_c_compressionLevel, kLevel);
  ZSTD_CCtx_setParameter(_impl->context.get(), ZSTD_c_checksumFlag, 1);
  _impl->out.open(_impl->partial, std::ios::binary | std::ios::trunc);
  const std::string header(kHeaderSize, '\0');
  _impl->out.write(header.data(), kHeaderSize);
  if (!_impl->out)
    _impl->fail("the pack could not be written");
}

PhFilePackWriter::~PhFilePackWriter() {
  if (_impl->finished)
    return;
  _impl->out.close();
  std::error_code ignored;
  fs::remove(_impl->partial, ignored);
}

bool PhFilePackWriter::add(const std::string &name, const fs::path &source) {
  std::ifstream in(source, std::ios::binary);
  std::error_code failed;
  const uint64_t size = fs::file_size(source, failed);
  if (!in || failed)
    return _impl->fail(std::format("{} could not be read", name));
  return _impl->add(name, size, [&](uint8_t *to, size_t count) {
    return static_cast<bool>(in.read(reinterpret_cast<char *>(to),
                                     static_cast<std::streamsize>(count)));
  });
}

bool PhFilePackWriter::add(const std::string &name,
                           const std::vector<uint8_t> &bytes) {
  size_t at = 0;
  return _impl->add(name, bytes.size(), [&](uint8_t *to, size_t count) {
    std::memcpy(to, bytes.data() + at, count);
    at += count;
    return true;
  });
}

bool PhFilePackWriter::finish() {
  if (_impl->finished || !_impl->error.empty())
    return _impl->finished;
  std::string index;
  append(index, static_cast<uint32_t>(_impl->entries.size()));
  for (const auto &[key, entry] : _impl->entries) {
    append(index, static_cast<uint32_t>(entry.name.size()));
    index += entry.name;
    append(index, entry.size);
    append(index, entry.offset);
    for (const uint32_t size : entry.stored)
      append(index, size);
  }
  std::string stored(ZSTD_compressBound(index.size()), '\0');
  const size_t made = ZSTD_compress2(_impl->context.get(), stored.data(),
                                     stored.size(), index.data(), index.size());
  if (ZSTD_isError(made) || index.size() > kLargestIndex)
    return _impl->fail("the pack holds too many files");
  std::string header(kMagic.begin(), kMagic.end());
  append(header, _impl->at);
  append(header, static_cast<uint64_t>(made));
  append(header, static_cast<uint64_t>(index.size()));
  _impl->out.write(stored.data(), static_cast<std::streamsize>(made));
  _impl->out.seekp(0);
  _impl->out.write(header.data(), static_cast<std::streamsize>(header.size()));
  _impl->out.close();
  std::error_code failed;
  if (_impl->out)
    fs::rename(_impl->partial, _impl->target, failed);
  if (!_impl->out || failed)
    return _impl->fail("the pack could not be written");
  _impl->finished = true;
  return true;
}

const std::string &PhFilePackWriter::error() const { return _impl->error; }
