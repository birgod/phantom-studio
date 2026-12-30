// What a model calls see-through is so where something is seen through it.

#include <codec/3d/PhCookedModel.hpp>
#include <codec/3d/PhModelOpacity.hpp>
#include <codec/PhCodecs.hpp>
#include <core/PhBase64.hpp>
#include <core/PhImage.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdint>
#include <filesystem>
#include <format>
#include <fstream>
#include <functional>
#include <string>
#include <system_error>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;

constexpr int kSide = 128;

// The pixels of a green picture, as much there as `alpha` says of each.
PhByteArray green(const std::function<float(float, float)> &alpha) {
  std::vector<uint8_t> pixels;
  for (int y = 0; y < kSide; ++y)
    for (int x = 0; x < kSide; ++x) {
      const float at = alpha((x + 0.5f) / kSide, (y + 0.5f) / kSide);
      for (const uint8_t value : {uint8_t(20), uint8_t(160), uint8_t(30),
                                  static_cast<uint8_t>(std::lround(
                                      std::clamp(at, 0.0f, 1.0f) * 255.0f))})
        pixels.push_back(value);
    }
  return PhByteArray(pixels.data(), pixels.size());
}

float whole(float, float) { return 1.0f; }
// A round leaf with a smooth edge.
float leaf(float u, float v) {
  return (0.35f - std::hypot(u - 0.5f, v - 0.5f)) * kSide + 0.5f;
}
float glass(float, float) { return 0.5f; }
// A model of a triangle that is said to be blended.
Ph3dDecodeResult modelWith(PhByteArray pixels, int channels = 4) {
  Ph3dDecodeResult model;
  Ph3dDecodeTexture texture;
  texture.width = texture.height = kSide;
  texture.channels = channels;
  texture.data = std::move(pixels);
  model.textures.push_back(std::move(texture));
  Ph3dDecodeMaterial material;
  material.transparent = true;
  material.baseColorMap = 0;
  model.materials.push_back(material);
  Ph3dDecodePrimitive primitive;
  primitive.material = 0;
  primitive.mesh.vertices.resize(3);
  for (auto &vertex : primitive.mesh.vertices)
    vertex.color = PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  primitive.mesh.indices = {0, 1, 2};
  model.primitives.push_back(std::move(primitive));
  return model;
}

// Whether it still is once that is settled.
bool isBlended(Ph3dDecodeResult model) {
  phSettleModelOpacity(model);
  EXPECT_EQ(model.materials[0].alphaCutoff, 0.0f);
  return model.materials[0].transparent;
}

} // namespace

TEST(PhModelOpacity, OneThatIsAllThereIsOpaque) {
  EXPECT_FALSE(isBlended(modelWith(green(whole))));
  std::vector<uint8_t> pixels(kSide * kSide * 3, 90);
  EXPECT_FALSE(
      isBlended(modelWith(PhByteArray(pixels.data(), pixels.size()), 3)))
      << "without an alpha";
}

TEST(PhModelOpacity, OneThatIsSeenThroughStaysAsTheFileSays) {
  EXPECT_TRUE(isBlended(modelWith(green(leaf)))) << "with its soft edges";
  EXPECT_TRUE(isBlended(modelWith(green(glass))));
  // One pixel is enough.
  EXPECT_TRUE(isBlended(modelWith(green([](float u, float v) {
    return std::min(u, v) * kSide > kSide - 1 ? 0.9f : 1.0f;
  }))));
}

TEST(PhModelOpacity, MoreThanItsPictureMayMakeItSeeThrough) {
  Ph3dDecodeResult model = modelWith(green(whole));
  model.materials[0].baseColor.a = 0.5f;
  EXPECT_TRUE(isBlended(model));
  model = modelWith(green(whole));
  model.materials[0].transmissionWeight = 1.0f;
  EXPECT_TRUE(isBlended(model));
  model = modelWith(green(whole));
  model.primitives[0].mesh.vertices[1].color.a = 0.0f;
  EXPECT_TRUE(isBlended(model)) << "by a vertex";
  model = modelWith(green(whole));
  model.materials[0].baseColorMap = -1;
  EXPECT_TRUE(isBlended(model)) << "there is no telling why";
  EXPECT_TRUE(isBlended(modelWith(PhByteArray())))
      << "of a picture that cannot be read";
}

TEST(PhModelOpacity, OneThatIsNotBlendedStaysAsItIs) {
  Ph3dDecodeResult model = modelWith(green(glass));
  model.materials[0].transparent = false;
  EXPECT_FALSE(isBlended(model));
}
// In a file: three materials said to be blended, and a cutout.
TEST(PhModelOpacity, AFileIsReadSo) {
  const fs::path dir =
      fs::temp_directory_path() /
      ("ph-opacity-" +
       std::to_string(
           std::chrono::steady_clock::now().time_since_epoch().count()));
  fs::create_directories(dir);
  const auto write = [&](const char *name, PhByteArray pixels) {
    return PhWriteImage(
        (dir / name).string(),
        PhImage(std::move(pixels), kSide, kSide, PhPixelFormat::RGBA8));
  };
  std::vector<uint8_t> bark(kSide * kSide * 3, 90);
  ASSERT_TRUE(PhWriteImage((dir / "bark.jpg").string(),
                           PhImage(PhByteArray(bark.data(), bark.size()), kSide,
                                   kSide, PhPixelFormat::RGB8)));
  ASSERT_TRUE(write("leaf.png", green(leaf)));
  ASSERT_TRUE(write("solid.png", green(whole)));
  const float corners[] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
  const std::string bytes(reinterpret_cast<const char *>(corners),
                          sizeof(corners));
  const std::string path = (dir / "Tree.gltf").string();
  std::string primitives, materials, textures;
  for (int i = 0; i < 4; ++i) {
    const char *comma = i > 0 ? "," : "";
    primitives += std::format(
        R"({}{{"attributes": {{"POSITION": 0}}, "material": {}}})", comma, i);
    materials += std::format(
        R"({}{{"alphaMode": "{}", "pbrMetallicRoughness":
           {{"baseColorTexture": {{"index": {}}}}}}})",
        comma, i == 3 ? "MASK" : "BLEND", i);
    // The last is of the leaf's picture too.
    textures += std::format(R"({}{{"source": {}}})", comma, i == 3 ? 1 : i);
  }
  std::ofstream(path, std::ios::binary)
      << R"({"asset": {"version": "2.0"}, "scene": 0,
  "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
  "images": [{"uri": "bark.jpg"}, {"uri": "leaf.png"}, {"uri": "solid.png"}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3,
                 "type": "VEC3", "min": [0,0,0], "max": [1,1,0]}],
  "bufferViews": [{"buffer": 0, "byteLength": 36}],
  "meshes": [{"primitives": [)"
      << primitives << R"(]}], "materials": [)" << materials
      << R"(], "textures": [)" << textures
      << R"(], "buffers": [{"byteLength": 36,
    "uri": "data:application/octet-stream;base64,)"
      << phBase64Encode(bytes) << R"("}]})";

  const std::vector<bool> isBlended{false, true, false, false};
  {
    PhSceneContainer3dResource model;
    ASSERT_TRUE(model.loadFromFile(path));
    ASSERT_EQ(model.materials().size(), 4u);
    for (size_t i = 0; i < 4; ++i) {
      const auto material = std::dynamic_pointer_cast<PhPbrMaterial3dResource>(
          model.materials()[i].material);
      ASSERT_TRUE(material);
      EXPECT_EQ(material->transparent(), isBlended[i]) << i;
      EXPECT_EQ(material->alphaCutoff(), i == 3 ? 0.5f : 0.0f) << i;
    }
  }
  // The same where only the files of the pictures are read.
  auto *codec = Ph3dCodecForExtension("gltf");
  ASSERT_TRUE(codec);
  Ph3dDecodeResult left;
  ASSERT_TRUE(
      codec->decode(path, left, {{"encodedPictures", PhVariant(true)}}));
  phSettleModelOpacity(left);
  ASSERT_EQ(left.materials.size(), 4u);
  for (size_t i = 0; i < 4; ++i) {
    EXPECT_EQ(left.materials[i].transparent, isBlended[i]) << i;
    EXPECT_GT(left.textures[i].encoded.size(), 0u) << "and they stay files";
  }
  const auto uses = phModelPictureUses(left);
  EXPECT_EQ(uses[0], PhPictureUse::Color);
  EXPECT_EQ(uses[1], PhPictureUse::Color);
  EXPECT_EQ(uses[2], PhPictureUse::Color);
  EXPECT_EQ(uses[3], PhPictureUse::Cutout);
  std::error_code ec;
  fs::remove_all(dir, ec);
}
