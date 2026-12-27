#include "codec/3d/PhMeshLevelStore.hpp"

#include "core/PhMesh3d.hpp"
#include "os/PhAtomicFile.hpp"
#include "os/PhFile.hpp"
#include "os/PhFilePath.hpp"

#include <algorithm>
#include <atomic>
#include <bit>
#include <cstring>
#include <filesystem>
#include <format>
#include <string_view>

#include <meshoptimizer.h>

namespace fs = std::filesystem;

namespace {

// ⚠️ Another number once phMakeMeshLevels makes others of a mesh, or a file is
// written another way: what is kept is taken for what it would make.
constexpr const char *kFolder = "cache://mesh-levels/v1";
constexpr uint32_t kMagic = 0x4c4d4850; // "PHML"
constexpr uintmax_t kMostBytes = uintmax_t{2} << 30;

// The same in every run and build, and as fast as memory is read: a scene can
// have hundreds of megabytes of vertices. Four lanes of eight bytes each, as
// xxHash has them.
class Fingerprint {
public:
  void add(const void *data, size_t size) {
    constexpr uint64_t kFirst = 0x9e3779b185ebca87ULL;
    constexpr uint64_t kSecond = 0xc2b2ae3d27d4eb4fULL;
    const auto *at = static_cast<const uint8_t *>(data);
    const uint64_t length = size;
    uint64_t lanes[4] = {_value ^ kFirst, _value + kSecond, _value,
                         _value - kFirst};
    const auto take = [&](const uint8_t *from) {
      for (int lane = 0; lane < 4; ++lane) {
        uint64_t word = 0;
        std::memcpy(&word, from + lane * sizeof(word), sizeof(word));
        lanes[lane] = std::rotl(lanes[lane] + word * kSecond, 31) * kFirst;
      }
    };
    for (; size >= 32; size -= 32, at += 32)
      take(at);
    if (size > 0) {
      uint8_t rest[32] = {};
      std::memcpy(rest, at, size);
      take(rest);
    }
    for (const uint64_t lane : lanes)
      _value = stirred(_value ^ lane) * kFirst;
    _value = stirred(_value ^ length);
  }
  template <typename T> void add(const T &value) { add(&value, sizeof(value)); }
  uint64_t value() const { return _value; }

private:
  static uint64_t stirred(uint64_t value) {
    value = (value ^ (value >> 33)) * 0xff51afd7ed558ccdULL;
    value = (value ^ (value >> 33)) * 0xc4ceb9fe1a85ec53ULL;
    return value ^ (value >> 33);
  }

  uint64_t _value = 0x27d4eb2f165667c5ULL;
};

class Writer {
public:
  template <typename T> void number(const T &value) {
    _bytes.append(reinterpret_cast<const char *>(&value), sizeof(value));
  }
  void packed(const std::vector<unsigned char> &bytes, size_t size) {
    number(static_cast<uint64_t>(size));
    _bytes.append(reinterpret_cast<const char *>(bytes.data()), size);
  }
  void vertices(const void *data, size_t count, size_t size) {
    std::vector<unsigned char> bytes(
        meshopt_encodeVertexBufferBound(count, size));
    packed(bytes, meshopt_encodeVertexBuffer(bytes.data(), bytes.size(), data,
                                             count, size));
  }
  void indices(const uint32_t *data, size_t count, size_t vertexCount) {
    std::vector<unsigned char> bytes(
        meshopt_encodeIndexBufferBound(count, vertexCount));
    packed(bytes,
           meshopt_encodeIndexBuffer(bytes.data(), bytes.size(), data, count));
  }
  std::string take() { return std::move(_bytes); }

private:
  std::string _bytes;
};

// What it gives counts only while `isWhole`.
class Reader {
public:
  explicit Reader(std::string_view bytes) : _rest(bytes) {}

  template <typename T> T number() {
    T value{};
    const std::string_view bytes = taken(sizeof(T));
    if (isWhole)
      std::memcpy(&value, bytes.data(), sizeof(T));
    return value;
  }
  void vertices(void *to, size_t count, size_t size) {
    const std::string_view bytes = taken(number<uint64_t>());
    isWhole =
        isWhole && meshopt_decodeVertexBuffer(
                       to, count, size,
                       reinterpret_cast<const unsigned char *>(bytes.data()),
                       bytes.size()) == 0;
  }
  void indices(uint32_t *to, size_t count) {
    const std::string_view bytes = taken(number<uint64_t>());
    isWhole =
        isWhole && meshopt_decodeIndexBuffer(
                       to, count, sizeof(uint32_t),
                       reinterpret_cast<const unsigned char *>(bytes.data()),
                       bytes.size()) == 0;
  }

  bool isWhole = true;

private:
  std::string_view taken(uint64_t size) {
    isWhole = isWhole && size <= _rest.size();
    if (!isWhole)
      return {};
    const std::string_view bytes = _rest.substr(0, size);
    _rest.remove_prefix(size);
    return bytes;
  }

  std::string_view _rest;
};

std::string pathOf(const std::string &key) {
  return std::format("{}/{}", kFolder, key);
}

uint64_t fingerprintOf(std::string_view bytes) {
  Fingerprint print;
  print.add(bytes.data(), bytes.size());
  return print.value();
}

void sweep() {
  struct File {
    fs::path path;
    fs::file_time_type time;
    uintmax_t size;
  };
  std::vector<File> files;
  uintmax_t sum = 0;
  std::error_code ec;
  for (fs::directory_iterator at(PhFilePath::resolve(kFolder), ec), end;
       !ec && at != end; at.increment(ec)) {
    std::error_code gone;
    const File file{at->path(), at->last_write_time(gone), at->file_size(gone)};
    if (gone)
      continue;
    sum += file.size;
    files.push_back(file);
  }
  if (sum <= kMostBytes)
    return;
  std::ranges::sort(files, {}, &File::time);
  for (const File &file : files) {
    if (sum <= kMostBytes / 4 * 3)
      break;
    std::error_code kept;
    if (fs::remove(file.path, kept))
      sum -= file.size;
  }
}

} // namespace

std::string phMeshLevelsKey(const PhMesh3d &mesh) {
  Fingerprint print;
  print.add(mesh.topology());
  print.add(mesh.vertexData().data(), mesh.vertexData().size());
  print.add(mesh.indexData().data(), mesh.indexData().size());
  print.add(mesh.secondTexCoords().data(),
            mesh.secondTexCoords().size() * sizeof(PhVector2f));
  print.add(mesh.subMeshes().data(),
            mesh.subMeshes().size() * sizeof(PhMesh3d::PhSubMesh3d));
  return std::format("{:016x}-{:x}-{:x}", print.value(), mesh.vertexCount(),
                     mesh.indexCount());
}

std::optional<std::vector<PhMeshLevel>>
phReadMeshLevels(const std::string &key) {
  const std::string path = pathOf(key);
  if (!PhFile::isFile(path))
    return std::nullopt;
  std::string bytes;
  {
    PhFile file(path);
    if (!file.open(PhFile::ReadOnly))
      return std::nullopt;
    bytes = file.readAll();
  }
  uint64_t print = 0;
  if (bytes.size() < sizeof(print))
    return std::nullopt;
  const std::string_view content(bytes.data(), bytes.size() - sizeof(print));
  std::memcpy(&print, bytes.data() + content.size(), sizeof(print));
  if (print != fingerprintOf(content))
    return std::nullopt;

  Reader reader(content);
  if (reader.number<uint32_t>() != kMagic)
    return std::nullopt;
  const auto count = reader.number<uint32_t>();
  std::vector<PhMeshLevel> levels;
  for (uint32_t i = 0; i < count && reader.isWhole; ++i) {
    PhMeshLevel level{std::make_shared<PhMesh3d>(), reader.number<float>()};
    const auto vertexCount = reader.number<uint32_t>();
    const auto indexCount = reader.number<uint32_t>();
    const bool hasSecond = reader.number<uint32_t>() != 0;
    const auto parts = reader.number<uint32_t>();
    for (uint32_t part = 0; part < parts && reader.isWhole; ++part)
      level.mesh->addSubMesh(reader.number<PhMesh3d::PhSubMesh3d>());
    if (!reader.isWhole)
      return std::nullopt;
    PhByteArray vertices(vertexCount * sizeof(PhMesh3d::Vertex));
    reader.vertices(vertices.data(), vertexCount, sizeof(PhMesh3d::Vertex));
    PhByteArray indices(indexCount * sizeof(uint32_t));
    reader.indices(reinterpret_cast<uint32_t *>(indices.data()), indexCount);
    level.mesh->setVertexData(std::move(vertices), vertexCount);
    level.mesh->setIndexData(std::move(indices), indexCount);
    if (hasSecond) {
      std::vector<PhVector2f> second(vertexCount);
      reader.vertices(second.data(), vertexCount, sizeof(PhVector2f));
      level.mesh->setSecondTexCoords(std::move(second));
    }
    levels.push_back(std::move(level));
  }
  if (!reader.isWhole)
    return std::nullopt;
  // It is of use: not the next to go.
  std::error_code ec;
  fs::last_write_time(PhFilePath::resolve(path),
                      fs::file_time_type::clock::now(), ec);
  return levels;
}

void phKeepMeshLevels(const std::string &key,
                      const std::vector<PhMeshLevel> &levels) {
  Writer writer;
  writer.number(kMagic);
  writer.number(static_cast<uint32_t>(levels.size()));
  for (const PhMeshLevel &level : levels) {
    const PhMesh3d &mesh = *level.mesh;
    writer.number(level.error);
    writer.number(mesh.vertexCount());
    writer.number(mesh.indexCount());
    writer.number(static_cast<uint32_t>(mesh.hasSecondTexCoords()));
    writer.number(static_cast<uint32_t>(mesh.subMeshes().size()));
    for (const PhMesh3d::PhSubMesh3d &part : mesh.subMeshes())
      writer.number(part);
    writer.vertices(mesh.vertexData().data(), mesh.vertexCount(),
                    sizeof(PhMesh3d::Vertex));
    writer.indices(reinterpret_cast<const uint32_t *>(mesh.indexData().data()),
                   mesh.indexCount(), mesh.vertexCount());
    if (mesh.hasSecondTexCoords())
      writer.vertices(mesh.secondTexCoords().data(), mesh.vertexCount(),
                      sizeof(PhVector2f));
  }
  std::string bytes = writer.take();
  const uint64_t print = fingerprintOf(bytes);
  bytes.append(reinterpret_cast<const char *>(&print), sizeof(print));
  phWriteFileAtomically(pathOf(key), bytes);

  static std::atomic<uint32_t> kept{0};
  if (kept.fetch_add(1) % 64 == 0)
    sweep();
}
