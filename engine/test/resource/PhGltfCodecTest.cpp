#include <codec/3d/Ph3dCodec.hpp>
#include <codec/3d/PhGltfWriter.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhBase64.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhTsdfVolume.hpp>
#include <os/PhFilePath.hpp>
#include "PhWebpFile.hpp"

#include <chrono>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// How glTF's data reaches the decode result: the layouts a file may store it
// in, the places it may keep it, and the primitive modes it may draw it with.
// tinygltf v3 parses the JSON and loads buffers; reading accessors, finding
// and decoding images and unrolling modes is the codec's own.
namespace {

namespace fs = std::filesystem;

class Fixture {
public:
  // Under a name that is not ASCII, as a user's folder may well be.
  Fixture()
      : _dir(
            fs::temp_directory_path() /
            PhFilePath::fromUtf8("ph-gltf-codec-" +
                                 std::to_string(std::chrono::steady_clock::now()
                                                    .time_since_epoch()
                                                    .count()) +
                                 "-モデル")) {
    fs::create_directories(_dir);
  }
  ~Fixture() {
    std::error_code ec;
    fs::remove_all(_dir, ec);
  }

  std::string write(const std::string &name, const std::string &contents) {
    const fs::path path = _dir / PhFilePath::fromUtf8(name);
    fs::create_directories(path.parent_path());
    std::ofstream out(path, std::ios::binary);
    out << contents;
    return PhFilePath::toUtf8(path);
  }

  bool writePng(const std::string &name, const PhColor &color) {
    const fs::path path = _dir / PhFilePath::fromUtf8(name);
    fs::create_directories(path.parent_path());
    auto image = PhImage::createSolid(2, 2, color);
    return image && PhWriteImage(PhFilePath::toUtf8(path), *image);
  }

  std::string readBack(const std::string &name) {
    std::ifstream in(_dir / PhFilePath::fromUtf8(name), std::ios::binary);
    return {std::istreambuf_iterator<char>(in), {}};
  }

private:
  fs::path _dir;
};

template <typename T>
void append(std::string &bytes, std::initializer_list<T> values) {
  for (T value : values)
    bytes.append(reinterpret_cast<const char *>(&value), sizeof(T));
}

std::string dataUri(const std::string &bytes) {
  return "data:application/octet-stream;base64," + phBase64Encode(bytes);
}

bool decode(const std::string &path, Ph3dDecodeResult &out) {
  auto *codec = Ph3dCodecForExtension(
      PhFilePath::fromUtf8(path).extension() == ".glb" ? "glb" : "gltf");
  return codec && codec->decode(path, out);
}

// A GLB: its JSON chunk padded with spaces, its binary chunk with zeros.
std::string glb(std::string json, std::string bin) {
  json.resize((json.size() + 3) & ~size_t(3), ' ');
  bin.resize((bin.size() + 3) & ~size_t(3), '\0');
  std::string out;
  append<uint32_t>(
      out, {0x46546C67u, 2u,
            static_cast<uint32_t>(12 + 8 + json.size() + 8 + bin.size())});
  append<uint32_t>(out, {static_cast<uint32_t>(json.size()), 0x4E4F534Au});
  out += json;
  append<uint32_t>(out, {static_cast<uint32_t>(bin.size()), 0x004E4942u});
  out += bin;
  return out;
}

const char *kOneTriangleScene = R"(
  "asset": {"version": "2.0"},
  "scene": 0,
  "scenes": [{"nodes": [0]}],
  "nodes": [{"mesh": 0}],)";

} // namespace

// Position and normal interleaved in one buffer view, 24 bytes apart. Read as
// if packed, every second vertex took the previous one's normal for a position.
TEST(PhGltfCodec, InterleavedAttributesFollowTheBufferViewsStride) {
  std::string bytes;
  append<float>(bytes, {0, 0, 0, 0, 0, 1, 1, 0, 0, 0, 0, 1, 0, 1, 0, 0, 0, 1});
  Fixture fixture;
  const std::string path = fixture.write(
      "interleaved.gltf", std::string("{") + kOneTriangleScene + R"(
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0, "NORMAL": 1}}]}],
  "accessors": [
    {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
     "min": [0,0,0], "max": [1,1,0]},
    {"bufferView": 0, "byteOffset": 12, "componentType": 5126, "count": 3,
     "type": "VEC3"}],
  "bufferViews": [{"buffer": 0, "byteLength": 72, "byteStride": 24}],
  "buffers": [{"byteLength": 72, "uri": ")" +
                              dataUri(bytes) + R"("}]
})");

  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, result));
  ASSERT_EQ(result.primitives.size(), 1u);
  const auto &vertices = result.primitives[0].mesh.vertices;
  ASSERT_EQ(vertices.size(), 3u);
  // Without indices the mirror into the engine rewinds by swapping the last
  // two vertices.
  EXPECT_FLOAT_EQ(vertices[2].position.x(), 1.0f);
  EXPECT_FLOAT_EQ(vertices[1].position.y(), 1.0f);
  for (const auto &vertex : vertices)
    EXPECT_FLOAT_EQ(vertex.normal.z(), -1.0f) // +Z, mirrored into the engine
        << "a normal was read from the position beside it";
}

// A mesh's morph targets: the offsets of each, named by the mesh's
// extras.targetNames, at the mesh's weights -- mirrored into the engine with
// the vertices, and swapped with them when the triangle is rewound.
TEST(PhGltfCodec, MorphTargetsComeWithTheirNamesAndWeights) {
  std::string bytes;
  append<float>(bytes, {0, 0, 0, 1, 0, 0, 0, 1, 0});        // positions
  append<float>(bytes, {0, 0, 0, 0, 0, 0.5f, 0.25f, 0, 0}); // Smile's offsets
  append<float>(bytes, {0, 0, 0, 0, 0, 0, 0, 0, 0});        // Blink's
  append<float>(bytes, {0, 0, 1, 0, 0, 1, 0, 0, 1});        // Blink's normals
  Fixture fixture;
  const std::string path =
      fixture.write("morphs.gltf", std::string("{") + kOneTriangleScene + R"(
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0},
                              "targets": [{"POSITION": 1},
                                          {"POSITION": 2, "NORMAL": 3}]}],
              "weights": [0.5, 0],
              "extras": {"targetNames": ["Smile", "Blink"]}}],
  "accessors": [
    {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
     "min": [0,0,0], "max": [1,1,0]},
    {"bufferView": 1, "componentType": 5126, "count": 3, "type": "VEC3"},
    {"bufferView": 2, "componentType": 5126, "count": 3, "type": "VEC3"},
    {"bufferView": 3, "componentType": 5126, "count": 3, "type": "VEC3"}],
  "bufferViews": [{"buffer": 0, "byteOffset": 0, "byteLength": 36},
                  {"buffer": 0, "byteOffset": 36, "byteLength": 36},
                  {"buffer": 0, "byteOffset": 72, "byteLength": 36},
                  {"buffer": 0, "byteOffset": 108, "byteLength": 36}],
  "buffers": [{"byteLength": 144, "uri": ")" +
                                       dataUri(bytes) + R"("}]
})");

  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, result));
  ASSERT_EQ(result.primitives.size(), 1u);
  const auto &mesh = result.primitives[0].mesh;
  ASSERT_EQ(mesh.morphTargets.size(), 2u);
  const auto &smile = mesh.morphTargets[0];
  const auto &blink = mesh.morphTargets[1];
  EXPECT_EQ(smile.name, "Smile");
  EXPECT_EQ(blink.name, "Blink");
  EXPECT_FLOAT_EQ(smile.weight, 0.5f);
  EXPECT_FLOAT_EQ(blink.weight, 0.0f);
  ASSERT_EQ(smile.positions.size(), 3u);
  EXPECT_TRUE(smile.normals.empty());
  // Each offset stays with its vertex, the depth mirrored. (Without normals
  // the decoder indexes the triangle to make them, so the rewind turns the
  // indices over and the vertices stay put.)
  EXPECT_EQ(mesh.indices, (std::vector<uint32_t>{0, 2, 1}));
  EXPECT_FLOAT_EQ(mesh.vertices[1].position.x(), 1.0f);
  EXPECT_FLOAT_EQ(smile.positions[1].z(), -0.5f);
  EXPECT_FLOAT_EQ(smile.positions[2].x(), 0.25f);
  ASSERT_EQ(blink.normals.size(), 3u);
  for (const auto &offset : blink.normals)
    EXPECT_FLOAT_EQ(offset.z(), -1.0f);
}

// glTF lets texture coordinates and colours be normalized integers, and a
// colour have no alpha. Read as floats they were noise.
TEST(PhGltfCodec, NormalizedIntegersAndThreeChannelColoursAreRead) {
  std::string bytes;
  append<float>(bytes, {0, 0, 0, 1, 0, 0, 0, 1, 0});   // 36
  append<uint16_t>(bytes, {0, 0, 65535, 0, 0, 32768}); // 12 -> 48
  append<uint8_t>(bytes, {255, 0, 0, 0, 0, 255, 0, 0, 0, 0, 255, 0}); // 12
  Fixture fixture;
  const std::string path = fixture.write(
      "normalized.gltf", std::string("{") + kOneTriangleScene + R"(
  "meshes": [{"primitives": [{"attributes":
    {"POSITION": 0, "TEXCOORD_0": 1, "COLOR_0": 2}}]}],
  "accessors": [
    {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
     "min": [0,0,0], "max": [1,1,0]},
    {"bufferView": 1, "componentType": 5123, "normalized": true, "count": 3,
     "type": "VEC2"},
    {"bufferView": 2, "componentType": 5121, "normalized": true, "count": 3,
     "type": "VEC3"}],
  "bufferViews": [
    {"buffer": 0, "byteLength": 36},
    {"buffer": 0, "byteOffset": 36, "byteLength": 12},
    {"buffer": 0, "byteOffset": 48, "byteLength": 12, "byteStride": 4}],
  "buffers": [{"byteLength": 60, "uri": ")" +
                             dataUri(bytes) + R"("}]
})");

  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, result));
  const auto &vertices = result.primitives.at(0).mesh.vertices;
  ASSERT_EQ(vertices.size(), 3u);
  EXPECT_FLOAT_EQ(vertices[1].texCoord.x(), 1.0f);
  EXPECT_NEAR(vertices[2].texCoord.y(), 0.5f, 1e-4f);
  EXPECT_FLOAT_EQ(vertices[0].color.r, 1.0f);
  EXPECT_FLOAT_EQ(vertices[1].color.g, 1.0f);
  EXPECT_FLOAT_EQ(vertices[2].color.b, 1.0f);
  for (const auto &vertex : vertices)
    EXPECT_FLOAT_EQ(vertex.color.a, 1.0f) << "a colour without alpha is opaque";
}

// The buffer is a file of its own, named the way exporters name things, in a
// folder whose name is not ASCII: tinygltf's own reader (fopen) cannot open
// that on Windows, and v3 hands the URI over still percent-encoded.
TEST(PhGltfCodec, AnExternalBufferIsReadFromBesideTheFile) {
  std::string bytes;
  append<float>(bytes, {0, 0, 0, 1, 0, 0, 0, 1, 0});
  append<uint16_t>(bytes, {0, 1, 2});
  Fixture fixture;
  fixture.write("my model.bin", bytes);
  const std::string path =
      fixture.write("external.gltf", std::string("{") + kOneTriangleScene + R"(
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "indices": 1}]}],
  "accessors": [
    {"bufferView": 0, "componentType": 5126, "count": 3, "type": "VEC3",
     "min": [0,0,0], "max": [1,1,0]},
    {"bufferView": 1, "componentType": 5123, "count": 3, "type": "SCALAR"}],
  "bufferViews": [
    {"buffer": 0, "byteLength": 36},
    {"buffer": 0, "byteOffset": 36, "byteLength": 6}],
  "buffers": [{"byteLength": 42, "uri": "my%20model.bin"}]
})");

  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, result));
  const auto &mesh = result.primitives.at(0).mesh;
  EXPECT_EQ(mesh.vertices.size(), 3u);
  EXPECT_EQ(mesh.indices.size(), 3u);
}

// A missing buffer is a file that cannot be read, not an empty mesh.
TEST(PhGltfCodec, AMissingBufferFailsTheDecode) {
  Fixture fixture;
  const std::string path =
      fixture.write("missing.gltf", std::string("{") + kOneTriangleScene + R"(
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0}}]}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3,
                 "type": "VEC3", "min": [0,0,0], "max": [1,1,0]}],
  "bufferViews": [{"buffer": 0, "byteLength": 36}],
  "buffers": [{"byteLength": 36, "uri": "nowhere.bin"}]
})");
  Ph3dDecodeResult result;
  EXPECT_FALSE(decode(path, result));
}

// Images are found by the codec: one in a textures folder beside the model's
// own (tinygltf refuses ".." for what it reads itself).
TEST(PhGltfCodec, ImagesAreFoundBesideTheModel) {
  Fixture fixture;
  if (!fixture.writePng("textures/albedo.png", PhColor(0.0f, 1.0f, 0.0f, 1.0f)))
    GTEST_SKIP() << "no PNG encoder available";
  std::string bytes;
  append<float>(bytes, {0, 0, 0, 1, 0, 0, 0, 1, 0});
  const std::string path = fixture.write(
      "models/textured.gltf", std::string("{") + kOneTriangleScene + R"(
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "material": 0}]}],
  "materials": [{"pbrMetallicRoughness": {"baseColorTexture": {"index": 0}}}],
  "textures": [{"source": 0}],
  "images": [{"uri": "../textures/albedo.png"}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3,
                 "type": "VEC3", "min": [0,0,0], "max": [1,1,0]}],
  "bufferViews": [{"buffer": 0, "byteLength": 36}],
  "buffers": [{"byteLength": 36, "uri": ")" +
                                  dataUri(bytes) + R"("}]
})");

  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, result));
  ASSERT_EQ(result.materials.size(), 1u);
  ASSERT_EQ(result.materials[0].baseColorMap, 0);
  const auto &texture = result.textures.at(0);
  EXPECT_EQ(texture.width, 2);
  ASSERT_GE(texture.data.size(), 2u);
  EXPECT_EQ(texture.data.data()[1], 255) << "the image is green";
}

// The codec reads a material's texture index without a range check of its
// own: this fails if tinygltf stops rejecting one the file has no texture for.
TEST(PhGltfCodec, AMaterialTextureIndexOutOfRangeRejectsTheFile) {
  Fixture fixture;
  std::string bytes;
  append<float>(bytes, {0, 0, 0, 1, 0, 0, 0, 1, 0});
  const std::string path =
      fixture.write("broken.gltf", std::string("{") + kOneTriangleScene + R"(
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "material": 0}]}],
  "materials": [{"normalTexture": {"index": 7}}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3,
                 "type": "VEC3", "min": [0,0,0], "max": [1,1,0]}],
  "bufferViews": [{"buffer": 0, "byteLength": 36}],
  "buffers": [{"byteLength": 36, "uri": ")" +
                                       dataUri(bytes) + R"("}]
})");
  Ph3dDecodeResult result;
  EXPECT_FALSE(decode(path, result));
}

// MASK is a cutout, drawn opaque: blended, the hair over a face was drawn
// over or under it by object rather than by depth.
TEST(PhGltfCodec, MaskIsACutoutAndBlendIsTransparent) {
  Fixture fixture;
  std::string bytes;
  append<float>(bytes, {0, 0, 0, 1, 0, 0, 0, 1, 0});
  const std::string path =
      fixture.write("alpha.gltf", std::string("{") + kOneTriangleScene + R"(
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "material": 0}]}],
  "materials": [{"alphaMode": "MASK", "alphaCutoff": 0.3},
                {"alphaMode": "MASK"},
                {"alphaMode": "BLEND"},
                {}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3,
                 "type": "VEC3", "min": [0,0,0], "max": [1,1,0]}],
  "bufferViews": [{"buffer": 0, "byteLength": 36}],
  "buffers": [{"byteLength": 36, "uri": ")" +
                                      dataUri(bytes) + R"("}]
})");
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, result));
  ASSERT_EQ(result.materials.size(), 4u);
  EXPECT_FALSE(result.materials[0].transparent);
  EXPECT_FLOAT_EQ(result.materials[0].alphaCutoff, 0.3f);
  EXPECT_FLOAT_EQ(result.materials[1].alphaCutoff, 0.5f) << "glTF's default";
  EXPECT_TRUE(result.materials[2].transparent);
  EXPECT_EQ(result.materials[2].alphaCutoff, 0.0f);
  EXPECT_FALSE(result.materials[3].transparent);
  EXPECT_EQ(result.materials[3].alphaCutoff, 0.0f);
}

// Every texture comes, in the file's order and knowing its index there: an
// extension's material (a VRM's shade map) names one no core slot does.
TEST(PhGltfCodec, EveryTextureComesWithItsIndexInTheFile) {
  Fixture fixture;
  if (!fixture.writePng("red.png", PhColor(1.0f, 0.0f, 0.0f, 1.0f)) ||
      !fixture.writePng("blue.png", PhColor(0.0f, 0.0f, 1.0f, 1.0f)))
    GTEST_SKIP() << "no PNG encoder available";
  std::string bytes;
  append<float>(bytes, {0, 0, 0, 1, 0, 0, 0, 1, 0});
  const std::string path =
      fixture.write("extension.gltf", std::string("{") + kOneTriangleScene + R"(
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "material": 0}]}],
  "materials": [{"pbrMetallicRoughness": {"baseColorTexture": {"index": 1}}}],
  "textures": [{"source": 0}, {"source": 1}],
  "images": [{"uri": "red.png"}, {"uri": "blue.png"}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3,
                 "type": "VEC3", "min": [0,0,0], "max": [1,1,0]}],
  "bufferViews": [{"buffer": 0, "byteLength": 36}],
  "buffers": [{"byteLength": 36, "uri": ")" +
                                          dataUri(bytes) + R"("}]
})");
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, result));
  ASSERT_EQ(result.textures.size(), 2u) << "the one no material uses too";
  EXPECT_EQ(result.textures[0].source, 0);
  EXPECT_EQ(result.textures[1].source, 1);
  EXPECT_EQ(result.textures[0].data.data()[0], 255) << "red first";
  EXPECT_EQ(result.materials[0].baseColorMap, 1);
}

// EXT_texture_webp: a texture names a WebP, alone or beside a picture for those
// that read none.
TEST(PhGltfCodec, ATexturesWebpIsTheOneShown) {
  Fixture fixture;
  ASSERT_TRUE(fixture.writePng("red.png", PhColor(1.0f, 0.0f, 0.0f, 1.0f)));
  fixture.write("blue.webp", webpFile(1, 1, {0, 0, 255, 255}));
  std::string bytes;
  append<float>(bytes, {0, 0, 0, 1, 0, 0, 0, 1, 0});
  const std::string path =
      fixture.write("webp.gltf", std::string("{") + kOneTriangleScene + R"(
  "extensionsUsed": ["EXT_texture_webp"],
  "extensionsRequired": ["EXT_texture_webp"],
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "material": 0}]}],
  "materials": [{"pbrMetallicRoughness": {"baseColorTexture": {"index": 0}}}],
  "textures": [
    {"extensions": {"EXT_texture_webp": {"source": 1}}},
    {"source": 0, "extensions": {"EXT_texture_webp": {"source": 1}}},
    {"source": 0, "extensions": {"EXT_texture_webp": {"source": 9}}}],
  "images": [{"uri": "red.png"},
             {"uri": "blue.webp", "mimeType": "image/webp"}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3,
                 "type": "VEC3", "min": [0,0,0], "max": [1,1,0]}],
  "bufferViews": [{"buffer": 0, "byteLength": 36}],
  "buffers": [{"byteLength": 36, "uri": ")" +
                                     dataUri(bytes) + R"("}]
})");
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, result));
  ASSERT_EQ(result.textures.size(), 3u);
  EXPECT_EQ(result.textures[0].data.data()[2], 255) << "blue";
  EXPECT_EQ(result.textures[1].data.data()[0], 0) << "blue, not red";
  EXPECT_EQ(result.textures[2].data.data()[0], 255) << "no such image: red";
  EXPECT_EQ(result.materials[0].baseColorMap, 0);
}

// A GLB keeps its picture in a buffer view of the binary chunk.
TEST(PhGltfCodec, AGlbsEmbeddedImageIsDecoded) {
  Fixture fixture;
  if (!fixture.writePng("red.png", PhColor(1.0f, 0.0f, 0.0f, 1.0f)))
    GTEST_SKIP() << "no PNG encoder available";
  const std::string png = fixture.readBack("red.png");

  std::string bin;
  append<float>(bin, {0, 0, 0, 1, 0, 0, 0, 1, 0});
  bin += png;
  const std::string json = std::string("{") + kOneTriangleScene + R"(
  "meshes": [{"primitives": [{"attributes": {"POSITION": 0}, "material": 0}]}],
  "materials": [{"pbrMetallicRoughness": {"baseColorTexture": {"index": 0}}}],
  "textures": [{"source": 0}],
  "images": [{"bufferView": 1, "mimeType": "image/png"}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3,
                 "type": "VEC3", "min": [0,0,0], "max": [1,1,0]}],
  "bufferViews": [{"buffer": 0, "byteLength": 36},
                  {"buffer": 0, "byteOffset": 36, "byteLength": )" +
                           std::to_string(png.size()) + R"(}],
  "buffers": [{"byteLength": )" +
                           std::to_string(36 + png.size()) + R"(}]
})";
  const std::string path = fixture.write("embedded.glb", glb(json, bin));

  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, result));
  ASSERT_EQ(result.materials.at(0).baseColorMap, 0);
  ASSERT_GE(result.textures.at(0).data.size(), 1u);
  EXPECT_EQ(result.textures[0].data.data()[0], 255) << "the image is red";
}

// Strips are unrolled into the triangle list the engine draws, and lines stay
// lines. Before, every primitive was read as a triangle list.
TEST(PhGltfCodec, StripsAreUnrolledAndLinesStayLines) {
  std::string bytes;
  append<float>(bytes, {0, 0, 0, 1, 0, 0, 0, 1, 0, 1, 1, 0});
  Fixture fixture;
  const std::string path =
      fixture.write("modes.gltf", std::string("{") + kOneTriangleScene + R"(
  "meshes": [{"primitives": [
    {"attributes": {"POSITION": 0}, "mode": 5},
    {"attributes": {"POSITION": 0}, "mode": 3}]}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 4,
                 "type": "VEC3", "min": [0,0,0], "max": [1,1,0]}],
  "bufferViews": [{"buffer": 0, "byteLength": 48}],
  "buffers": [{"byteLength": 48, "uri": ")" +
                                      dataUri(bytes) + R"("}]
})");

  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, result));
  ASSERT_EQ(result.primitives.size(), 2u);
  const auto &strip = result.primitives[0].mesh;
  EXPECT_EQ(strip.topology, Ph3dDecodeTopology::Triangles);
  EXPECT_EQ(strip.indices.size(), 6u)
      << "four strip vertices are two triangles";
  const auto &line = result.primitives[1].mesh;
  EXPECT_EQ(line.topology, Ph3dDecodeTopology::Lines);
  EXPECT_EQ(line.indices.size(), 6u)
      << "four strip vertices are three segments";
}

// KHR_lights_punctual: in lux and candela, along -Z there and +Z here. A file
// may be nothing but its lights.
TEST(PhGltfCodec, LightsComeWithTheirNodes) {
  Fixture fixture;
  const auto path = fixture.write("lights.gltf", R"({
  "asset": {"version": "2.0"},
  "extensionsUsed": ["KHR_lights_punctual"],
  "extensions": {"KHR_lights_punctual": {"lights": [
    {"type": "directional", "name": "Sun", "intensity": 3},
    {"type": "point", "color": [1, 0.5, 0], "intensity": 4},
    {"type": "spot", "intensity": 9, "range": 6,
     "spot": {"innerConeAngle": 0.2, "outerConeAngle": 0.5}}]}},
  "scenes": [{"nodes": [0, 1, 2, 3]}],
  "nodes": [
    {"extensions": {"KHR_lights_punctual": {"light": 2}},
     "translation": [1, 2, 3]},
    {"extensions": {"KHR_lights_punctual": {"light": 0}}},
    {"extensions": {"KHR_lights_punctual": {"light": 1}}},
    {"name": "Bare"}]
})");
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, result));
  using Kind = Ph3dDecodeLight::Kind;
  ASSERT_EQ(result.lights.size(), 3u);
  ASSERT_EQ(result.nodes.size(), 4u);
  EXPECT_EQ(result.nodes[3].light, -1);

  const auto &spot = result.lights[result.nodes[0].light];
  EXPECT_EQ(spot.kind, Kind::Spot);
  EXPECT_TRUE(spot.isInUnits);
  EXPECT_FLOAT_EQ(spot.intensity, 9.0f);
  EXPECT_FLOAT_EQ(spot.range, 6.0f);
  EXPECT_NEAR(spot.spotAngle, 28.6479f, 1e-3f);
  EXPECT_NEAR(spot.innerSpotAngle, 11.4592f, 1e-3f);
  EXPECT_FLOAT_EQ(result.nodes[0].position.z(), -3.0f);

  const auto &sun = result.lights[result.nodes[1].light];
  EXPECT_EQ(sun.kind, Kind::Directional);
  EXPECT_EQ(sun.name, "Sun");
  EXPECT_FLOAT_EQ(sun.intensity, 3.0f);

  const auto &bulb = result.lights[result.nodes[2].light];
  EXPECT_EQ(bulb.kind, Kind::Point);
  EXPECT_FLOAT_EQ(bulb.color.g, 0.5f);
  EXPECT_FLOAT_EQ(bulb.range, 20.0f); // a hundredth of it is left there
}

// A mesh the engine made goes out as a GLB and comes back as it was: its
// points, normals and colours, each triangle still facing out.
TEST(PhGltfWriter, AMeshComesBackAsItWent) {
  Fixture fixture;
  std::vector<PhPointCloud::Point> points;
  for (int i = -20; i <= 20; ++i)
    for (int j = -20; j <= 20; ++j)
      points.push_back(
          {PhVector3f(i * 0.02f, j * 0.02f, 1.0f + 0.1f * i * 0.02f),
           PhColor(0.2f, 0.6f, 0.9f), 0.0f});
  PhPointCloud cloud;
  cloud.setPoints(points);
  PhTsdfVolume volume(0.03f);
  volume.integrate(cloud, PhMatrix4f::Identity());
  const PhMesh3d mesh = volume.mesh();
  ASSERT_TRUE(mesh.isValid());

  const std::string path = fixture.write("scan.glb", "");
  std::string error;
  ASSERT_TRUE(phWriteGlb(mesh, path, error)) << error;
  Ph3dDecodeResult result;
  ASSERT_TRUE(decode(path, result));
  ASSERT_EQ(result.primitives.size(), 1u);
  const Ph3dDecodeMesh &back = result.primitives[0].mesh;
  ASSERT_EQ(back.vertices.size(), mesh.vertexCount());
  ASSERT_EQ(back.indices.size(), mesh.indexCount());

  std::vector<PhMesh3d::Vertex> sent(mesh.vertices().begin(),
                                     mesh.vertices().end());
  std::vector<uint32_t> sentIndices(mesh.indexCount());
  std::memcpy(sentIndices.data(), mesh.indexData().data(),
              sentIndices.size() * sizeof(uint32_t));
  for (size_t i = 0; i < sent.size(); ++i) {
    EXPECT_TRUE(back.vertices[i].position.isApprox(sent[i].position, 1e-6f));
    EXPECT_TRUE(back.vertices[i].normal.isApprox(sent[i].normal, 1e-6f));
    EXPECT_NEAR(back.vertices[i].color.b, 0.9f, 0.01f);
  }
  // Wound as it was: (b - a) x (c - a) along the normals, towards the sensor.
  EXPECT_EQ(back.indices, sentIndices);
}
