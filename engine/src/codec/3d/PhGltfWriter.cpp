#include "codec/3d/PhGltfWriter.hpp"

#include "os/PhAtomicFile.hpp"

#include <algorithm>
#include <cstdint>
#include <cstring>
#include <limits>
#include <vector>

#include <nlohmann/json.hpp>

namespace {

// glTF's numbers for what it reads.
constexpr int kFloat = 5126;
constexpr int kUnsignedInt = 5125;
constexpr int kArrayBuffer = 34962;
constexpr int kElementArrayBuffer = 34963;

template <typename T> void append(std::vector<uint8_t> &out, const T &value) {
  const auto *bytes = reinterpret_cast<const uint8_t *>(&value);
  out.insert(out.end(), bytes, bytes + sizeof(T));
}

void pad(std::vector<uint8_t> &out, uint8_t with) {
  while (out.size() % 4)
    out.push_back(with);
}

} // namespace

bool phWriteGlb(const PhMesh3d &mesh, const std::string &path,
                std::string &error) {
  if (mesh.getTopology() != PhMesh3d::Topology::Triangles ||
      mesh.getVertexCount() == 0 || mesh.getIndexCount() < 3) {
    error = "There is no surface to write.";
    return false;
  }
  const uint32_t count = mesh.getVertexCount();
  std::vector<PhMesh3d::Vertex> vertices(count);
  std::memcpy(vertices.data(), mesh.getVertexData().data(),
              count * sizeof(PhMesh3d::Vertex));
  std::vector<uint32_t> indices(mesh.getIndexCount());
  std::memcpy(indices.data(), mesh.getIndexData().data(),
              indices.size() * sizeof(uint32_t));

  // The binary chunk: positions, normals, colours, indices, each a view.
  std::vector<uint8_t> bin;
  float lo[3], hi[3];
  std::fill(lo, lo + 3, std::numeric_limits<float>::max());
  std::fill(hi, hi + 3, std::numeric_limits<float>::lowest());
  for (const PhMesh3d::Vertex &v : vertices) {
    const float p[3] = {v.position.x(), v.position.y(), -v.position.z()};
    for (int i = 0; i < 3; ++i) {
      append(bin, p[i]);
      lo[i] = std::min(lo[i], p[i]);
      hi[i] = std::max(hi[i], p[i]);
    }
  }
  const size_t normalsAt = bin.size();
  for (const PhMesh3d::Vertex &v : vertices) {
    append(bin, v.normal.x());
    append(bin, v.normal.y());
    append(bin, -v.normal.z());
  }
  const size_t colorsAt = bin.size();
  for (const PhMesh3d::Vertex &v : vertices) {
    append(bin, v.color.r);
    append(bin, v.color.g);
    append(bin, v.color.b);
    append(bin, v.color.a);
  }
  const size_t indicesAt = bin.size();
  for (size_t t = 0; t + 2 < indices.size(); t += 3) {
    append(bin, indices[t]);
    append(bin, indices[t + 2]);
    append(bin, indices[t + 1]);
  }
  const size_t indicesEnd = bin.size();
  pad(bin, 0);

  using nlohmann::json;
  json doc;
  doc["asset"] = {{"version", "2.0"}, {"generator", "Phantom Studio"}};
  doc["scene"] = 0;
  doc["scenes"] = json::array({{{"nodes", json::array({0})}}});
  doc["nodes"] = json::array({{{"mesh", 0}}});
  doc["materials"] = json::array({{{"pbrMetallicRoughness",
                                    {{"baseColorFactor", {1, 1, 1, 1}},
                                     {"metallicFactor", 0},
                                     {"roughnessFactor", 1}}}}});
  doc["meshes"] = json::array(
      {{{"primitives",
         json::array(
             {{{"attributes", {{"POSITION", 0}, {"NORMAL", 1}, {"COLOR_0", 2}}},
               {"indices", 3},
               {"material", 0}}})}}});
  doc["buffers"] = json::array({{{"byteLength", bin.size()}}});
  const auto view = [](size_t offset, size_t length, int target) {
    return json{{"buffer", 0},
                {"byteOffset", offset},
                {"byteLength", length},
                {"target", target}};
  };
  doc["bufferViews"] = json::array(
      {view(0, normalsAt, kArrayBuffer),
       view(normalsAt, colorsAt - normalsAt, kArrayBuffer),
       view(colorsAt, indicesAt - colorsAt, kArrayBuffer),
       view(indicesAt, indicesEnd - indicesAt, kElementArrayBuffer)});
  doc["accessors"] = json::array({{{"bufferView", 0},
                                   {"componentType", kFloat},
                                   {"count", count},
                                   {"type", "VEC3"},
                                   {"min", {lo[0], lo[1], lo[2]}},
                                   {"max", {hi[0], hi[1], hi[2]}}},
                                  {{"bufferView", 1},
                                   {"componentType", kFloat},
                                   {"count", count},
                                   {"type", "VEC3"}},
                                  {{"bufferView", 2},
                                   {"componentType", kFloat},
                                   {"count", count},
                                   {"type", "VEC4"}},
                                  {{"bufferView", 3},
                                   {"componentType", kUnsignedInt},
                                   {"count", indices.size() / 3 * 3},
                                   {"type", "SCALAR"}}});

  std::string text = doc.dump();
  while (text.size() % 4)
    text.push_back(' ');

  // The container: a header, then the JSON chunk and the binary chunk.
  std::vector<uint8_t> file;
  const uint32_t total =
      static_cast<uint32_t>(12 + 8 + text.size() + 8 + bin.size());
  append(file, uint32_t{0x46546C67}); // "glTF"
  append(file, uint32_t{2});
  append(file, total);
  append(file, static_cast<uint32_t>(text.size()));
  append(file, uint32_t{0x4E4F534A}); // "JSON"
  file.insert(file.end(), text.begin(), text.end());
  append(file, static_cast<uint32_t>(bin.size()));
  append(file, uint32_t{0x004E4942}); // "BIN"
  file.insert(file.end(), bin.begin(), bin.end());

  if (!phWriteFileAtomically(
          path, std::string_view(reinterpret_cast<const char *>(file.data()),
                                 file.size()))) {
    error = "Cannot write " + path + ".";
    return false;
  }
  return true;
}
