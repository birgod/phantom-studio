// The pictures of a model are compressed for the GPU the first time it is read,
// and it has those the next time (PhPictureCompressor).

#include <PhEngine.hpp>
#include <codec/3d/PhModelPictures.hpp>
#include <codec/PhCodecs.hpp>
#include <codec/image/PhPictureStore.hpp>
#include <core/PhBase64.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuSettings.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/PhPictureCompressor.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <settings/PhSettingsServer.hpp>

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <fstream>
#include <memory>
#include <string>

#include "../PhTestDirectories.hpp"
#include <gtest/gtest.h>

namespace {

constexpr int kSide = 256;

// A smooth picture: a colour, or which way gentle bumps face.
std::shared_ptr<PhImage> picture(bool isNormal) {
  auto made = std::make_shared<PhImage>(kSide, kSide, PhPixelFormat::RGB8);
  for (int y = 0; y < kSide; ++y)
    for (int x = 0; x < kSide; ++x) {
      uint8_t *to = made->data() + (y * kSide + x) * 3;
      const float u = std::sin(x * 0.05f) * 0.5f;
      const float v = std::cos(y * 0.05f) * 0.5f;
      const float third =
          isNormal ? std::sqrt(1.0f - u * u - v * v) : u * v * 2.0f;
      const float values[] = {u, v, third};
      for (int c = 0; c < 3; ++c)
        to[c] = static_cast<uint8_t>(std::lround((values[c] + 1.0f) * 127.5f));
    }
  return made;
}

// Green dots, and black that nobody is to see between them.
std::shared_ptr<PhImage> leaves() {
  auto made = std::make_shared<PhImage>(kSide, kSide, PhPixelFormat::RGBA8);
  for (int i = 0; i < kSide * kSide; ++i) {
    const bool isLeaf = (i % kSide + i / kSide) % 2 == 0;
    const uint8_t pixel[] = {0, uint8_t(isLeaf ? 200 : 0), 0,
                             uint8_t(isLeaf ? 255 : 0)};
    std::memcpy(made->data() + i * 4, pixel, 4);
  }
  return made;
}

// How far off the worst channel of any pixel is.
int worstOf(const PhImage &one, const PhImage &other) {
  if (one.width() != other.width() || one.height() != other.height())
    return 256;
  const size_t count = static_cast<size_t>(one.width()) * one.height();
  int worst = 0;
  for (size_t i = 0; i < count; ++i)
    for (int c = 0; c < 3; ++c)
      worst = std::max(
          worst, std::abs(int(one.data()[i * one.bytesPerPixel() + c]) -
                          int(other.data()[i * other.bytesPerPixel() + c])));
  return worst;
}

class PhPictures : public ::testing::Test {
protected:
  static bool _engineReady;

  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    PhFile::removeAll("cache://pictures");
    compressor().setEnabled(true);
    if (!compressor().isEnabled())
      GTEST_SKIP() << "the GPU samples no such blocks";
    writeModel();
  }
  void TearDown() override {
    if (!_engineReady)
      return;
    compressor().stop();
    compressor().setEnabled(false);
    PhSettingsServer::section<PhGpuSettings>()->compressTextures = true;
    resources().destroyAll();
  }

  static PhResourceServer &resources() {
    return PhEngine::instance().getSubsystem<PhResourceServer>();
  }
  static PhPictureCompressor &compressor() {
    return resources().pictureCompressor();
  }

  // A triangle with a colour and a normal map, and one whose colour is to be
  // seen pixel by pixel.
  void writeModel() {
    _path = PhFilePath::toUtf8(phTestFile("Model.gltf"));
    const auto beside = [this](const char *name) {
      return PhFilePath::toUtf8(PhFilePath::fromUtf8(_path).parent_path() /
                                name);
    };
    ASSERT_TRUE(PhWriteImage(beside("color.png"), *picture(false)));
    ASSERT_TRUE(PhWriteImage(beside("bumps.png"), *picture(true)));
    const float corners[] = {0, 0, 0, 1, 0, 0, 0, 1, 0};
    const std::string bytes(reinterpret_cast<const char *>(corners),
                            sizeof(corners));
    std::ofstream(PhFilePath::fromUtf8(_path), std::ios::binary)
        << R"({"asset": {"version": "2.0"}, "scene": 0,
  "scenes": [{"nodes": [0]}], "nodes": [{"mesh": 0}],
  "meshes": [{"primitives": [
    {"attributes": {"POSITION": 0}, "material": 0},
    {"attributes": {"POSITION": 0}, "material": 1}]}],
  "materials": [
    {"pbrMetallicRoughness": {"baseColorTexture": {"index": 0}},
     "normalTexture": {"index": 1}},
    {"pbrMetallicRoughness": {"baseColorTexture": {"index": 2}}}],
  "samplers": [{"magFilter": 9728, "minFilter": 9728}],
  "textures": [{"source": 0}, {"source": 1}, {"source": 0, "sampler": 0}],
  "images": [{"uri": "color.png"}, {"uri": "bumps.png"}],
  "accessors": [{"bufferView": 0, "componentType": 5126, "count": 3,
                 "type": "VEC3", "min": [0,0,0], "max": [1,1,0]}],
  "bufferViews": [{"buffer": 0, "byteLength": 36}],
  "buffers": [{"byteLength": 36,
    "uri": "data:application/octet-stream;base64,)"
        << phBase64Encode(bytes) << R"("}]})";
  }

  // As a project that is opened reads it.
  std::shared_ptr<PhSceneContainer3dResource> open() {
    resources().destroyAll();
    auto model = std::dynamic_pointer_cast<PhSceneContainer3dResource>(
        resources().createInternal("model", [this] {
          auto made = std::make_shared<PhSceneContainer3dResource>();
          return made->loadFromFile(_path) ? made : nullptr;
        }));
    if (model)
      model->publishInto(resources());
    return model;
  }
  static std::shared_ptr<PhImageTextureResource>
  textureOf(const PhSceneContainer3dResource &model, size_t index) {
    return index < model.textures().size()
               ? std::dynamic_pointer_cast<PhImageTextureResource>(
                     model.textures()[index].texture)
               : nullptr;
  }
  static PhPixelFormat formatOf(const PhSceneContainer3dResource &model,
                                size_t index) {
    const auto texture = textureOf(model, index);
    return texture && texture->image() ? texture->image()->format()
                                       : PhPixelFormat::Unknown;
  }

  std::string _path;
};

bool PhPictures::_engineReady = false;

} // namespace

TEST_F(PhPictures, AreCompressedTheNextTimeTheModelIsRead) {
  auto model = open();
  ASSERT_TRUE(model);
  ASSERT_EQ(model->textures().size(), 3u);
  for (size_t i = 0; i < 3; ++i)
    EXPECT_EQ(formatOf(*model, i), PhPixelFormat::RGB8) << i;
  EXPECT_EQ(worstOf(*textureOf(*model, 0)->image(), *picture(false)), 0);
  ASSERT_TRUE(compressor().waitUntilDone(std::chrono::seconds(60)));

  model = open();
  ASSERT_TRUE(model);
  EXPECT_EQ(formatOf(*model, 0), PhPixelFormat::BC7_RGBA);
  EXPECT_EQ(formatOf(*model, 1), PhPixelFormat::BC5_RG);
  EXPECT_EQ(formatOf(*model, 2), PhPixelFormat::RGB8)
      << "to be seen pixel by pixel";
  EXPECT_EQ(textureOf(*model, 0)->image()->mipmaps().size(), 8u);
  // Whoever reads the pixels finds what the file has.
  EXPECT_LE(worstOf(*textureOf(*model, 0)->acquireImage(), *picture(false)), 6);
  EXPECT_LE(worstOf(*textureOf(*model, 1)->acquireImage(), *picture(true)), 6);
}

TEST_F(PhPictures, AreAsTheFileHasThemWhereThatIsSaid) {
  ASSERT_TRUE(open());
  ASSERT_TRUE(compressor().waitUntilDone(std::chrono::seconds(60)));
  const auto model = open();
  ASSERT_TRUE(model);
  ASSERT_EQ(formatOf(*model, 0), PhPixelFormat::BC7_RGBA);

  textureOf(*model, 0)->setCompression(PhTextureCompression::None);
  ASSERT_TRUE(resources().waitForLoads(std::chrono::seconds(60)));
  ASSERT_EQ(formatOf(*model, 0), PhPixelFormat::RGB8);
  EXPECT_EQ(worstOf(*textureOf(*model, 0)->image(), *picture(false)), 0);
  EXPECT_EQ(formatOf(*model, 1), PhPixelFormat::BC5_RG) << "the other stays";
}

TEST_F(PhPictures, AreAsTheFileHasThemWithTheSettingOff) {
  ASSERT_TRUE(open());
  ASSERT_TRUE(compressor().waitUntilDone(std::chrono::seconds(60)));
  PhSettingsServer::section<PhGpuSettings>()->compressTextures = false;
  const auto model = open();
  ASSERT_TRUE(model);
  for (size_t i = 0; i < 3; ++i)
    EXPECT_EQ(formatOf(*model, i), PhPixelFormat::RGB8) << i;
}

TEST_F(PhPictures, OneThatIsNotAllThereIsMadeAgain) {
  const std::string file = "what a picture's file holds";
  const std::string key =
      phPictureKey(file.data(), file.size(), PhPictureUse::Color);
  EXPECT_NE(key, phPictureKey(file.data(), file.size(), PhPictureUse::Data));
  EXPECT_FALSE(phReadKeptPicture(key));
  phKeepPicture(key, *picture(false));
  const auto kept = phReadKeptPicture(key);
  ASSERT_TRUE(kept);
  EXPECT_EQ(worstOf(*kept, *picture(false)), 0);

  const std::string path = "cache://pictures/v1/" + key;
  std::string bytes;
  {
    PhFile whole(path);
    ASSERT_TRUE(whole.open(PhFile::ReadOnly));
    bytes = whole.readAll();
  }
  bytes[bytes.size() / 2] ^= 1;
  std::ofstream(PhFilePath::resolve(path), std::ios::binary) << bytes;
  EXPECT_FALSE(phReadKeptPicture(key));
}

TEST_F(PhPictures, OfColoursAreAveragedAsLight) {
  ASSERT_TRUE(
      PhWriteImage(PhFilePath::toUtf8(
                       PhFilePath::fromUtf8(_path).parent_path() / "color.png"),
                   *leaves()));
  compressor().setEnabled(false);
  const auto model = open();
  ASSERT_TRUE(model);
  const auto texture = textureOf(*model, 0);
  ASSERT_TRUE(texture && texture->image());
  ASSERT_EQ(texture->image()->format(), PhPixelFormat::RGBA8);
  ASSERT_EQ(texture->image()->mipmaps().size(), 8u);
  for (const auto &level : texture->image()->mipmaps()) {
    EXPECT_NEAR(level->data()[1], 200, 1) << level->width();
    EXPECT_NEAR(level->data()[3], 128, 1) << level->width();
  }
  EXPECT_EQ(formatOf(*model, 1), PhPixelFormat::RGB8);
  EXPECT_TRUE(textureOf(*model, 1)->image()->mipmaps().empty())
      << "the GPU makes those";
  EXPECT_TRUE(textureOf(*model, 2)->image()->mipmaps().empty())
      << "to be seen pixel by pixel";

  // Said not to have them it has none, and has them again after.
  texture->setMipmaps(false);
  ASSERT_TRUE(resources().waitForLoads(std::chrono::seconds(60)));
  EXPECT_TRUE(texture->image()->mipmaps().empty());
  texture->setMipmaps(true);
  ASSERT_TRUE(resources().waitForLoads(std::chrono::seconds(60)));
  EXPECT_EQ(texture->image()->mipmaps().size(), 8u);
}

TEST_F(PhPictures, OneWithoutMipmapsIsNotCompressed) {
  ASSERT_TRUE(open());
  ASSERT_TRUE(compressor().waitUntilDone(std::chrono::seconds(60)));
  const auto model = open();
  ASSERT_TRUE(model);
  ASSERT_EQ(formatOf(*model, 0), PhPixelFormat::BC7_RGBA);
  textureOf(*model, 0)->setMipmaps(false);
  ASSERT_TRUE(resources().waitForLoads(std::chrono::seconds(60)));
  EXPECT_EQ(formatOf(*model, 0), PhPixelFormat::RGB8);
  EXPECT_TRUE(textureOf(*model, 0)->image()->mipmaps().empty());
  EXPECT_EQ(formatOf(*model, 1), PhPixelFormat::BC5_RG) << "the other stays";
}

TEST_F(PhPictures, LeftInTheirFilesAreTheSame) {
  auto *codec = Ph3dCodecForExtension("gltf");
  ASSERT_TRUE(codec);
  Ph3dDecodeResult read, left;
  ASSERT_TRUE(codec->decode(_path, read));
  ASSERT_TRUE(
      codec->decode(_path, left, {{"encodedPictures", PhVariant(true)}}));
  ASSERT_EQ(read.textures.size(), 3u);
  ASSERT_EQ(left.textures.size(), 3u);
  for (size_t i = 0; i < 3; ++i) {
    EXPECT_GT(left.textures[i].encoded.size(), 0u);
    ASSERT_TRUE(phDecodeModelPicture(left.textures[i]));
    ASSERT_EQ(left.textures[i].data.size(), read.textures[i].data.size());
    EXPECT_EQ(std::memcmp(left.textures[i].data.data(),
                          read.textures[i].data.data(),
                          read.textures[i].data.size()),
              0);
  }
}
