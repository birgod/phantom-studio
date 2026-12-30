#include "codec/3d/PhMeshLevelStore.hpp"

#include "core/PhFingerprint.hpp"
#include "core/PhMesh3d.hpp"
#include "os/PhDiskCache.hpp"

#include <cstring>
#include <format>
#include <string_view>
#include <utility>

#include <meshoptimizer.h>

namespace {

constexpr uint32_t kMagic = 0x4c4d4850; // "PHML"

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

const PhDiskCache &cache() {
  // ⚠️ Another number once phMakeMeshLevels makes others of a mesh, or a file is
  // written another way: what is kept is taken for what it would make.
  static const PhDiskCache kept("cache://mesh-levels/v3", uintmax_t{2} << 30);
  return kept;
}

} // namespace

std::string phMeshLevelsKey(const PhMesh3d &mesh) {
  PhFingerprint print;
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
  const auto content = cache().read(key);
  if (!content)
    return std::nullopt;

  Reader reader(*content);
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
    const auto regions = reader.number<uint32_t>();
    for (uint32_t region = 0; region < regions && reader.isWhole; ++region)
      level.regions.push_back(reader.number<PhMeshRegion>());
    const auto stored = reader.number<uint32_t>();
    if (!reader.isWhole)
      return std::nullopt;
    PhByteArray vertices(stored * sizeof(PhMesh3d::Vertex));
    if (stored > 0)
      reader.vertices(vertices.data(), stored, sizeof(PhMesh3d::Vertex));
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
    writer.number(static_cast<uint32_t>(level.regions.size()));
    for (const PhMeshRegion &region : level.regions)
      writer.number(region);
    // None where they are the mesh's own.
    const uint32_t stored = mesh.vertexData().empty() ? 0 : mesh.vertexCount();
    writer.number(stored);
    if (stored > 0)
      writer.vertices(mesh.vertexData().data(), stored,
                      sizeof(PhMesh3d::Vertex));
    writer.indices(reinterpret_cast<const uint32_t *>(mesh.indexData().data()),
                   mesh.indexCount(), mesh.vertexCount());
    if (mesh.hasSecondTexCoords())
      writer.vertices(mesh.secondTexCoords().data(), mesh.vertexCount(),
                      sizeof(PhVector2f));
  }
  cache().keep(key, writer.take());
}
