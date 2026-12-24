#include "PhStepCache.hpp"

#include "core/PhLog.hpp"
#include "network/PhWebhookSignature.hpp"
#include "os/PhAtomicFile.hpp"
#include "os/PhFilePath.hpp"
#include "PhStepReader.hpp"

#include <cstring>
#include <filesystem>
#include <format>
#include <fstream>
#include <iterator>
#include <system_error>
#include <type_traits>
#include <vector>

namespace fs = std::filesystem;

namespace {

// ⚠️ Goes up whenever the same file would now give another result: a change in
// PhStepReader, in the version of Open CASCADE or in what is written here.
constexpr uint32_t Version = 1;
constexpr std::string_view Magic = "PHSTEP\r\n";
constexpr std::string_view Extension = ".meshes";

std::string shortHash(std::string_view data) {
  return phHexEncode(phSha256(data)).substr(0, 32);
}

class Writer {
public:
  template <typename T> void value(const T &value) {
    static_assert(std::is_trivially_copyable_v<T>);
    _data.append(reinterpret_cast<const char *>(&value), sizeof(T));
  }
  void text(const std::string &text) {
    value(static_cast<uint32_t>(text.size()));
    _data.append(text);
  }
  template <typename T> void list(const std::vector<T> &items) {
    static_assert(std::is_trivially_copyable_v<T>);
    value(static_cast<uint32_t>(items.size()));
    _data.append(reinterpret_cast<const char *>(items.data()),
                 items.size() * sizeof(T));
  }
  void raw(std::string_view bytes) { _data.append(bytes); }
  std::string take() { return std::move(_data); }

private:
  std::string _data;
};

// Every read says whether it was there: a file cut short is no entry.
class Reader {
public:
  explicit Reader(std::string_view data) : _data(data) {}

  template <typename T> bool value(T &value) {
    static_assert(std::is_trivially_copyable_v<T>);
    if (_data.size() < sizeof(T))
      return false;
    std::memcpy(&value, _data.data(), sizeof(T));
    _data.remove_prefix(sizeof(T));
    return true;
  }
  bool text(std::string &text) {
    uint32_t size = 0;
    if (!value(size) || _data.size() < size)
      return false;
    text.assign(_data.substr(0, size));
    _data.remove_prefix(size);
    return true;
  }
  template <typename T> bool list(std::vector<T> &items) {
    uint32_t count = 0;
    if (!value(count) || _data.size() / sizeof(T) < count)
      return false;
    items.resize(count);
    if (count > 0)
      std::memcpy(items.data(), _data.data(), count * sizeof(T));
    _data.remove_prefix(count * sizeof(T));
    return true;
  }
  // The number of things to come, none of which takes no room at all.
  bool count(uint32_t &count) { return value(count) && count <= _data.size(); }
  bool raw(std::string_view bytes) {
    if (!_data.starts_with(bytes))
      return false;
    _data.remove_prefix(bytes.size());
    return true;
  }
  bool atEnd() const { return _data.empty(); }

private:
  std::string_view _data;
};

} // namespace

PhStepCache::PhStepCache(const std::string &path, const std::string &bytes,
                         const PhStepOptions &options) {
  const std::string how =
      std::format("{} {} {}", Version, options.zUp, options.maxError);
  _folder = PhFilePath::isProjectRootChosen() ? "project://.phantom/step"
                                              : "cache://step";
  // By its place in the project, which is the same wherever the project is.
  _tag = shortHash(PhFilePath::shorten(PhFilePath::resolveString(path)) + '\n' +
                   how)
             .substr(0, 12);
  _key = shortHash(shortHash(bytes) + '\n' + how);
}

std::string PhStepCache::find() const {
  const std::string suffix = "-" + _key + std::string(Extension);
  std::error_code error;
  for (fs::directory_iterator entry(PhFilePath::resolve(_folder), error), end;
       !error && entry != end; entry.increment(error))
    if (PhFilePath::toUtf8(entry->path().filename()).ends_with(suffix))
      return PhFilePath::toUtf8(entry->path());
  return {};
}

bool PhStepCache::contains() const { return !find().empty(); }

bool PhStepCache::load(Ph3dDecodeResult &out) const {
  const std::string path = find();
  if (path.empty())
    return false;
  {
    std::ifstream file(PhFilePath::fromUtf8(path), std::ios::binary);
    const std::string data{std::istreambuf_iterator<char>(file), {}};
    if (!decode(data, out)) {
      PH_LOG_WARN("PhStepCache: '{}' cannot be read and is made again", path);
      return false;
    }
  }
  // Made for a file that was elsewhere, before it was copied into the project
  // say: from now on it goes with this one.
  const fs::path entry = PhFilePath::fromUtf8(path);
  const std::string name = _tag + "-" + _key + std::string(Extension);
  if (PhFilePath::toUtf8(entry.filename()) != name) {
    std::error_code error;
    fs::rename(entry, entry.parent_path() / name, error);
  }
  return true;
}

void PhStepCache::store(const Ph3dDecodeResult &result) const {
  const std::string name = _tag + "-" + _key + std::string(Extension);
  // Where an export runs may be read only: it works on without.
  if (!phWriteFileAtomically(_folder + "/" + name, encode(result))) {
    PH_LOG_WARN("PhStepCache: cannot write to '{}': the file is converted "
                "again the next time",
                PhFilePath::resolveString(_folder));
    return;
  }
  // The entry of the file as it was before, now that this one is there.
  const fs::path folder = PhFilePath::resolve(_folder);
  std::vector<fs::path> stale;
  std::error_code error;
  for (fs::directory_iterator entry(folder, error), end; !error && entry != end;
       entry.increment(error)) {
    const std::string other = PhFilePath::toUtf8(entry->path().filename());
    if (other != name && other.starts_with(_tag + "-") &&
        other.ends_with(Extension))
      stale.push_back(entry->path());
  }
  for (const fs::path &path : stale)
    fs::remove(path, error);
}

std::string PhStepCache::encode(const Ph3dDecodeResult &result) {
  Writer out;
  out.raw(Magic);
  out.value(Version);

  out.value(static_cast<uint32_t>(result.materials.size()));
  for (const auto &material : result.materials) {
    out.text(material.name);
    out.value(std::array{material.baseColor.r, material.baseColor.g,
                         material.baseColor.b, material.baseColor.a});
    out.value(static_cast<uint8_t>(material.transparent));
    out.value(static_cast<uint8_t>(material.doubleSided));
  }

  out.value(static_cast<uint32_t>(result.primitives.size()));
  for (const auto &primitive : result.primitives) {
    out.text(primitive.mesh.name);
    out.value(static_cast<int32_t>(primitive.material));
    // Without colours and texture coordinates: a STEP file's have none.
    std::vector<std::array<float, 6>> vertices;
    vertices.reserve(primitive.mesh.vertices.size());
    for (const auto &vertex : primitive.mesh.vertices)
      vertices.push_back({vertex.position.x(), vertex.position.y(),
                          vertex.position.z(), vertex.normal.x(),
                          vertex.normal.y(), vertex.normal.z()});
    out.list(vertices);
    out.list(primitive.mesh.indices);
  }

  out.value(static_cast<uint32_t>(result.nodes.size()));
  for (const auto &node : result.nodes) {
    out.text(node.name);
    out.value(static_cast<int32_t>(node.parent));
    out.value(std::array{
        node.position.x(), node.position.y(), node.position.z(),
        node.rotation.x(), node.rotation.y(), node.rotation.z(),
        node.rotation.w(), node.scale.x(), node.scale.y(), node.scale.z()});
    out.list(
        std::vector<int32_t>(node.primitives.begin(), node.primitives.end()));
  }
  return out.take();
}

bool PhStepCache::decode(const std::string &data, Ph3dDecodeResult &out) {
  Reader in(data);
  uint32_t version = 0;
  if (!in.raw(Magic) || !in.value(version) || version != Version)
    return false;

  Ph3dDecodeResult result;
  uint32_t count = 0;
  if (!in.count(count))
    return false;
  result.materials.resize(count);
  for (auto &material : result.materials) {
    std::array<float, 4> color{};
    uint8_t transparent = 0, doubleSided = 0;
    if (!in.text(material.name) || !in.value(color) || !in.value(transparent) ||
        !in.value(doubleSided))
      return false;
    material.baseColor = PhColor(color[0], color[1], color[2], color[3]);
    material.transparent = transparent != 0;
    material.doubleSided = doubleSided != 0;
  }

  if (!in.count(count))
    return false;
  result.primitives.resize(count);
  for (auto &primitive : result.primitives) {
    int32_t material = -1;
    std::vector<std::array<float, 6>> vertices;
    if (!in.text(primitive.mesh.name) || !in.value(material) ||
        !in.list(vertices) || !in.list(primitive.mesh.indices))
      return false;
    for (const uint32_t index : primitive.mesh.indices)
      if (index >= vertices.size())
        return false;
    primitive.material = material;
    primitive.mesh.vertices.reserve(vertices.size());
    for (const auto &[x, y, z, nx, ny, nz] : vertices)
      primitive.mesh.vertices.push_back(
          {PhVector3f(x, y, z), PhVector3f(nx, ny, nz),
           PhColor(1.0f, 1.0f, 1.0f, 1.0f), PhVector2f::Zero()});
  }

  if (!in.count(count))
    return false;
  result.nodes.resize(count);
  for (auto &node : result.nodes) {
    int32_t parent = -1;
    std::array<float, 10> placed{};
    std::vector<int32_t> primitives;
    if (!in.text(node.name) || !in.value(parent) || !in.value(placed) ||
        !in.list(primitives))
      return false;
    node.parent = parent;
    node.position = PhVector3f(placed[0], placed[1], placed[2]);
    node.rotation = PhQuaternionf(placed[6], placed[3], placed[4], placed[5]);
    node.scale = PhVector3f(placed[7], placed[8], placed[9]);
    node.primitives.assign(primitives.begin(), primitives.end());
  }
  if (!in.atEnd())
    return false;
  out = std::move(result);
  return true;
}
