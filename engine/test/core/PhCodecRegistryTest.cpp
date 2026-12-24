#include <codec/PhCodecMeta.hpp>
#include <codec/PhCodecs.hpp>
#include <reflection/PhReflection.hpp>

#include <algorithm>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// Test codecs claim one made-up extension and refuse everything else, so they
// are discovered by the real registry without disturbing image decoding.
namespace {

constexpr const char *kTestExt = "phtest";

bool isTestExt(const char *ext) {
  return ext && std::strcmp(ext, kTestExt) == 0;
}

const std::vector<std::string> &testExtensions() {
  static const std::vector<std::string> extensions = {kTestExt};
  return extensions;
}

class BaselineTestCodec : public PhImageCodecInterface {
public:
  const char *name() const override { return "baseline"; }
  const std::vector<std::string> &extensions() const override {
    return testExtensions();
  }
  bool canDecode(const uint8_t *, size_t, const char *ext) const override {
    return isTestExt(ext);
  }
  bool decode(const uint8_t *, size_t, PhImageDecodeResult &,
              const PhImageDecodeParams & = {}) const override {
    return false;
  }
  bool canEncode(const char *ext) const override { return isTestExt(ext); }
};

// Same input, higher priority: must win regardless of registration order.
class PreferredTestCodec : public PhImageCodecInterface {
public:
  const char *name() const override { return "preferred"; }
  const std::vector<std::string> &extensions() const override {
    return testExtensions();
  }
  bool canDecode(const uint8_t *, size_t, const char *ext) const override {
    return isTestExt(ext);
  }
  bool decode(const uint8_t *, size_t, PhImageDecodeResult &,
              const PhImageDecodeParams & = {}) const override {
    return false;
  }
};

// Added at runtime rather than reflected.
class ManualTestCodec : public PhImageCodecInterface {
public:
  const char *name() const override { return "manual"; }
  const std::vector<std::string> &extensions() const override {
    return testExtensions();
  }
  bool canDecode(const uint8_t *, size_t, const char *ext) const override {
    return isTestExt(ext);
  }
  bool decode(const uint8_t *, size_t, PhImageDecodeResult &,
              const PhImageDecodeParams & = {}) const override {
    return false;
  }
};

PhImageCodecInterface *findForTestExt() {
  return PhImageCodecs().findIf([](const PhImageCodecInterface &c) {
    return c.canDecode(nullptr, 0, kTestExt);
  });
}

} // namespace

PH_REGISTRATION {
  PhType<BaselineTestCodec>("BaselineTestCodec")
      .constructor<>()
      .base<PhImageCodecInterface>();
  PhType<PreferredTestCodec>("PreferredTestCodec")
      .constructor<>()
      .base<PhImageCodecInterface>()
      .typeMeta(PhMeta::Priority, 50);
}

// Writing a reflected codec class is the whole registration: nothing calls a
// register function, yet the registry finds it.
TEST(PhCodecRegistryTest, DiscoversReflectedCodecs) {
  PhImageCodecInterface *codec = findForTestExt();
  ASSERT_NE(codec, nullptr);
}

// typeMeta("priority") decides, not registration order.
TEST(PhCodecRegistryTest, HigherPriorityWins) {
  PhImageCodecInterface *codec = findForTestExt();
  ASSERT_NE(codec, nullptr);
  EXPECT_STREQ(codec->name(), "preferred");
}

// A runtime-configured codec outranks every reflected one, and removing it
// restores the reflected choice.
TEST(PhCodecRegistryTest, ManualCodecTakesPrecedence) {
  auto manual = std::make_shared<ManualTestCodec>();
  PhImageCodecs().add(manual);
  ASSERT_NE(findForTestExt(), nullptr);
  EXPECT_STREQ(findForTestExt()->name(), "manual");

  PhImageCodecs().remove("manual");
  ASSERT_NE(findForTestExt(), nullptr);
  EXPECT_STREQ(findForTestExt()->name(), "preferred");
}

// The built-in image codecs are discovered the same way, so decoding works with
// no engine initialized (PhImage lives below the subsystem layer).
TEST(PhCodecRegistryTest, BuiltInImageCodecsAreDiscovered) {
  constexpr uint8_t pngHeader[] = {0x89, 'P', 'N', 'G', 0x0D, 0x0A, 0x1A, 0x0A};
  auto *png = PhImageCodecs().findIf([&](const PhImageCodecInterface &c) {
    return c.canDecode(pngHeader, sizeof(pngHeader), "png");
  });
  ASSERT_NE(png, nullptr);

  auto *encoder = PhImageCodecs().findIf(
      [](const PhImageCodecInterface &c) { return c.canEncode("png"); });
  ASSERT_NE(encoder, nullptr);
}

// What dialogs offer and image textures claim is what some codec reads, each
// format once, and a codec takes every extension it lists.
TEST(PhCodecRegistryTest, ImageExtensionsAreTheOnesThatAreRead) {
  const auto extensions = PhCodecExtensions("ImageCodecInterface");
  for (const std::string ext : {"png", "jpg", "jpeg", "exr", "hdr", kTestExt})
    EXPECT_EQ(std::ranges::count(extensions, ext), 1) << ext;
  for (const auto &codec : PhImageCodecs().all()) {
    EXPECT_FALSE(codec->extensions().empty()) << codec->name();
    for (const std::string &ext : codec->extensions())
      EXPECT_TRUE(codec->canDecode(nullptr, 0, ext.c_str()))
          << codec->name() << " ." << ext;
  }
}

TEST(PhCodecRegistryTest, PatternsAreAFileDialogs) {
  const std::string patterns =
      " " + PhCodecPatterns("ImageCodecInterface") + " ";
  EXPECT_NE(patterns.find(" *.png "), std::string::npos) << patterns;
  EXPECT_NE(patterns.find(" *.phtest "), std::string::npos) << patterns;
  EXPECT_EQ(PhCodecPatterns("NoSuchInterface"), "");
}

// A domain with no codec compiled in resolves to nothing rather than crashing.
TEST(PhCodecRegistryTest, UnknownInputResolvesToNull) {
  EXPECT_EQ(PhImageCodecs().findIf([](const PhImageCodecInterface &c) {
    return c.canDecode(nullptr, 0, "definitely-not-a-format");
  }),
            nullptr);
  EXPECT_EQ(Ph3dCodecForExtension("definitely-not-a-format"), nullptr);
}

// The 3D codecs are discovered too (gltf/glb/fbx handled by the built-ins).
TEST(PhCodecRegistryTest, BuiltIn3dCodecsAreDiscovered) {
  for (const char *ext : {"gltf", "glb", "fbx"}) {
    EXPECT_NE(Ph3dCodecForExtension(ext), nullptr)
        << "no 3D codec for ." << ext;
  }
}

// Before a plugin's code goes every codec registry is emptied, whichever layer
// keeps it (the scene's file importers are not in codec/): a registry is on
// the list from its construction, and off it at its destruction.
TEST(PhCodecRegistryTest, EveryRegistryIsRefreshedBeforeAPluginGoes) {
  struct Counting : PhCodecRegistryBase {
    int refreshed = 0;
    void refresh() override { ++refreshed; }
  };
  Counting kept;
  {
    Counting gone;
    PhRefreshCodecs();
    EXPECT_EQ(gone.refreshed, 1);
  }
  PhRefreshCodecs();
  EXPECT_EQ(kept.refreshed, 2);
}
