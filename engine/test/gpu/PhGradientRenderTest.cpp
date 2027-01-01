#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhGradient.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhTargetTerms.hpp>
#include <resource/vector/PhSvgResource.hpp>
#include <scene/PhSceneColorMode.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhGroupLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>
#include <scene/composite/components/PhSvgLayerComponent.hpp>
#include "PhCanvasPixels.hpp"

#include <algorithm>
#include <cstdint>
#include <filesystem>
#include <fstream>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// What shows an SDR scene has 8 bits, and a slow gradient has values between
// their steps: whatever draws it, and however, it comes out without bands.
namespace {

namespace fs = std::filesystem;
constexpr int kWide = 512, kBlock = 16;
constexpr float kUnder = 51.0f / 255.0f;

// Whatever it is made of is a mesh from the start.
class MeshRenderer : public PhRendererLayerComponent {
public:
  bool drawPaths2d(PhVectorCanvas2d &, const PhMatrix4f &) override {
    return false;
  }
};

enum class Kind { Paths, Mesh, Soft, Svg, SvgOfOneColor, SvgPicture, Count };
const char *nameOf(Kind kind) {
  constexpr const char *kNames[] = {"paths",
                                    "a mesh",
                                    "a mesh with a soft edge",
                                    "an SVG",
                                    "an SVG in one colour",
                                    "an SVG drawn first"};
  return kNames[static_cast<int>(kind)];
}

struct Stop {
  int grey; // of 255
  float opacity;
};

class PhGradientRender : public ::testing::Test {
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
    file = fs::temp_directory_path() / "PhGradientRender.svg";
  }
  void TearDown() override {
    std::error_code ignored;
    fs::remove(file, ignored);
  }

  template <typename Component> static Component *add(PhLayer &layer) {
    auto made = std::make_shared<Component>();
    auto *raw = made.get();
    layer.addComponent(std::move(made));
    return raw;
  }
  static PhLayer *over(PhLayer &in) {
    PhLayer *made = in.createChild("Layer");
    made->setSize({kWide, kWide});
    return made;
  }

  // From the left of the layer to its right.
  void fill(PhLayer &layer, Kind kind, const Stop &from, const Stop &to) {
    if (kind == Kind::Paths || kind == Kind::Mesh || kind == Kind::Soft) {
      auto *shape = add<PhShapeLayerComponent>(layer);
      const auto colorOf = [](const Stop &stop) {
        const float grey = static_cast<float>(stop.grey) / 255.0f;
        return PhColor(grey, grey, grey, stop.opacity);
      };
      shape->setFill(PhShapeLayerComponent::Fill::Linear);
      shape->setFillGradient(
          PhGradient({{0.0f, colorOf(from)}, {1.0f, colorOf(to)}}));
      shape->setGradientStart({0.0f, 0.5f});
      shape->setGradientEnd({1.0f, 0.5f});
      if (kind == Kind::Soft)
        shape->setFadeWidth(0.01f);
      return;
    }
    const auto stop = [](int at, const Stop &of) {
      const std::string grey = std::to_string(of.grey);
      return "<stop offset='" + std::to_string(at) + "' stop-color='rgb(" +
             grey + "," + grey + "," + grey + ")' stop-opacity='" +
             std::to_string(of.opacity) + "'/>";
    };
    // What is masked is no mesh, but for an even mask over all of it.
    const bool isMasked = kind == Kind::SvgPicture;
    std::ofstream(file)
        << "<svg xmlns='http://www.w3.org/2000/svg' viewBox='0 0 20 20' "
           "width='20' height='20'><defs><linearGradient id='g'>"
        << stop(0, from) << stop(1, to) << "</linearGradient>"
        << "<mask id='m'><rect width='19.7' height='20' fill='white'/></mask>"
        << "</defs><rect width='20' height='20' fill='url(#g)'"
        << (isMasked ? " mask='url(#m)'" : "") << "/></svg>";
    auto picture = std::make_shared<PhSvgResource>();
    picture->loadSource(file.string());
    picture->load();
    ASSERT_TRUE(picture->drawing()) << picture->status().message;
    ASSERT_EQ(picture->drawing()->document->isAllInPicture(), !isMasked);
    auto *svg = add<PhSvgLayerComponent>(layer);
    svg->setPicture(PhRef<PhSvgResource>(picture));
    if (kind == Kind::SvgOfOneColor) {
      const float grey = static_cast<float>(from.grey) / 255.0f;
      svg->setSingleColor(true);
      svg->setColor(PhColor(grey, grey, grey, 1.0f));
    }
  }

  // The red of each pixel. `look` has the layer with it, and the group it is in
  // if there is one.
  using Look = std::function<void(PhLayer &, PhRendererLayerComponent &)>;
  std::vector<uint8_t> picture(Kind kind, const Stop &from, const Stop &to,
                               bool isInGroup, const Look &look) {
    PhSceneComposite scene;
    scene.setColorMode(before.value_or(mode));
    PhLayer *canvas = scene.rootLayer()->createChild("Canvas");
    canvas->setSize({kWide, kWide});
    auto *shown = add<PhCanvasLayerComponent>(*canvas);
    shown->setBackgroundColor(PhColor(kUnder, kUnder, kUnder, 1.0f));
    PhLayer *group = isInGroup ? over(*canvas) : nullptr;
    if (group)
      add<PhGroupLayerComponent>(*group);
    PhLayer *layer = over(group ? *group : *canvas);
    PhRendererLayerComponent *renderer =
        kind == Kind::Mesh ? add<MeshRenderer>(*layer)
                           : add<PhRendererLayerComponent>(*layer);
    fill(*layer, kind, from, to);
    look(group ? *group : *layer, *renderer);
    scene.load();
    scene.advanceContent(0.1);
    scene.beginRenderEpoch();
    int width = 0, height = 0;
    if (before) {
      shown->renderToTexture(width, height);
      scene.setColorMode(mode);
      scene.advanceContent(0.2);
      scene.beginRenderEpoch();
    }
    const auto texture = shown->renderToTexture(width, height);
    auto *gpu = PhEngine::instance().findSubsystem<PhGpuServer>();
    if (!texture || !gpu || width != kWide || height != kWide)
      return {};
    auto commands = gpu->device()->acquireCommandBuffer();
    std::vector<uint8_t> bytes(size_t{4} * kWide * kWide);
    if (!commands || !phDownload8Bits(*commands, *texture, bytes.data()))
      return {};
    std::vector<uint8_t> out(size_t{kWide} * kWide);
    for (size_t i = 0; i < out.size(); ++i)
      out[i] = bytes[i * 4];
    return out;
  }

  fs::path file;
  PhSceneColorMode mode = PhSceneColorMode::Sdr;
  // What the scene is in before, if it changes while it is shown.
  std::optional<PhSceneColorMode> before;
};

bool PhGradientRender::_engineReady = false;

struct Way {
  const char *name;
  bool isInGroup, isFading;
  std::function<void(PhLayer &, PhRendererLayerComponent &)> look;
  // Of the grey and the opacity of the gradient there.
  std::function<float(float, float)> shown;

  // By how much of a step a place may be off more than another.
  double most(Kind kind, bool isFine) const {
    if (isFine)
      return 0.2;
    // ⚠️ What is under it is rounded when it is put over that, after all that is
    // known here, and by some GPUs (llvmpipe) apart from what is over it: a
    // step of it is left, but not two. Undithered it is more than one.
    if (isFading)
      return 1.0;
    if (kind != Kind::SvgPicture || isInGroup)
      return 0.1;
    // One of 8 bits that is half there falls between two steps, and a GPU may
    // take either.
    return std::string_view(name) == "half there" ? 1.0 : 0.5;
  }
};

std::vector<Way> ways() {
  using Blend = PhGroupLayerComponent::BlendMode;
  const auto asItIs = [](PhLayer &, auto &) {};
  const auto half = [](PhLayer &layer, auto &) { layer.setOpacity(0.5f); };
  const auto normal = [](float grey, float opacity) {
    return grey * opacity + kUnder * (1.0f - opacity);
  };
  const auto normalHalf = [normal](float grey, float opacity) {
    return normal(grey, opacity * 0.5f);
  };
  // Hidden by a tenth.
  const auto nearly = [](PhLayer &layer, auto &) { layer.setOpacity(0.9f); };
  const auto nearlyThere = [normal](float grey, float opacity) {
    return normal(grey, opacity * 0.9f);
  };
  return {
      {"as it is", false, false, asItIs, normal},
      {"half there", false, false, half, normalHalf},
      {"fading", false, true, asItIs, normal},
      {"fading, nearly there", false, true, nearly, nearlyThere},
      {"a fading group, nearly there", true, true, nearly, nearlyThere},
      {"added", false, false,
       [](PhLayer &, PhRendererLayerComponent &renderer) {
         renderer.setBlendMode(PhBlendMode2d::Additive);
       },
       [](float grey, float) { return grey + kUnder; }},
      {"a group", true, false, asItIs, normal},
      {"a group half there", true, false, half, normalHalf},
      {"a fading group", true, true, asItIs, normal},
      {"a fading group half there", true, true, half, normalHalf},
      {"a group's difference", true, false,
       [](PhLayer &layer, auto &) {
         layer.getComponent<PhGroupLayerComponent>()->setBlendMode(
             Blend::Difference);
       },
       [](float grey, float) { return kUnder - grey; }},
  };
}

} // namespace

TEST_F(PhGradientRender, HasNoBands) {
  for (const auto each : {PhSceneColorMode::Sdr, PhSceneColorMode::Sdr8})
    for (int i = 0; i < static_cast<int>(Kind::Count); ++i)
      for (const Way &way : ways()) {
        const Kind kind = static_cast<Kind>(i);
        // Without its own colours only how opaque it is changes.
        if (kind == Kind::SvgOfOneColor && !way.isFading)
          continue;
        mode = each;
        const bool isFine = mode == PhSceneColorMode::Sdr &&
                            phIsFinerThan8Bits(phSignalTargetFormat());
        // Those that are nearly opaque have bands in 8 bits.
        const bool isNearly = std::string(way.name).ends_with("nearly there");
        if (isNearly && !isFine)
          continue;
        SCOPED_TRACE(std::string(nameOf(kind)) + ", " + way.name + ", mode " +
                     std::to_string(static_cast<int>(mode)));
        const float opacity = isNearly ? 0.95f : 0.1f;
        const Stop from = way.isFading ? Stop{204, opacity} : Stop{26, 1.0f};
        const Stop to =
            way.isFading ? Stop{204, opacity + 0.04f} : Stop{33, 1.0f};
        const auto is = picture(kind, from, to, way.isInGroup, way.look);
        ASSERT_EQ(is.size(), size_t{kWide} * kWide);
        double least = 255.0, most = -255.0;
        for (int left = kBlock; left + 2 * kBlock <= kWide; left += kBlock) {
          double off = 0.0;
          for (int j = 0; j < kBlock * kBlock; ++j) {
            const int x = left + j % kBlock, y = 240 + j / kBlock;
            const float at = (static_cast<float>(x) + 0.5f) / kWide;
            const float grey = (static_cast<float>(from.grey) * (1.0f - at) +
                                static_cast<float>(to.grey) * at) /
                               255.0f;
            off += is[size_t{kWide} * y + x] -
                   255.0 * way.shown(grey, from.opacity * (1.0f - at) +
                                               to.opacity * at);
          }
          least = std::min(least, off / (kBlock * kBlock));
          most = std::max(most, off / (kBlock * kBlock));
        }
        EXPECT_LE(most - least, way.most(kind, isFine))
            << least << " to " << most;
        // A GPU may round what it blends the same way everywhere, which is no
        // band.
        EXPECT_LE(std::max(most, -least), 0.5);
      }
}

// Where both ends are one colour of 8 bits, every pixel has it.
TEST_F(PhGradientRender, AColourOf8BitsIsAsItIs) {
  for (const auto each : {PhSceneColorMode::Sdr, PhSceneColorMode::Sdr8})
    for (int i = 0; i < static_cast<int>(Kind::Count); ++i)
      for (const Way &way : ways()) {
        if (way.shown(0.5f, 1.0f) != 0.5f || way.isFading)
          continue;
        mode = each;
        for (const int grey : {0, 1, 26, 127, 200, 254, 255}) {
          const Kind kind = static_cast<Kind>(i);
          SCOPED_TRACE(std::string(nameOf(kind)) + ", " + way.name + ", " +
                       std::to_string(grey) + ", mode " +
                       std::to_string(static_cast<int>(mode)));
          const Stop stop{grey, 1.0f};
          const auto is = picture(kind, stop, stop, way.isInGroup, way.look);
          ASSERT_EQ(is.size(), size_t{kWide} * kWide);
          int others = 0;
          const int edge = kind == Kind::Soft ? 64 : kBlock;
          for (int y = edge; y < kWide - edge; ++y)
            for (int x = edge; x < kWide - edge; ++x)
              others += is[size_t{kWide} * y + x] != grey;
          EXPECT_EQ(others, 0);
        }
      }
}

// All that was drawn before is drawn again.
TEST_F(PhGradientRender, IsAsFineAsTheSceneIsNow) {
  using enum PhSceneColorMode;
  const Way way = ways()[2];
  for (int i = 0; i < static_cast<int>(Kind::Count); ++i)
    for (const auto &[from, to] :
         {std::pair(Sdr8, Sdr), std::pair(Sdr, Sdr8), std::pair(Hdr, Sdr)}) {
      const Kind kind = static_cast<Kind>(i);
      SCOPED_TRACE(std::string(nameOf(kind)) + ", " +
                   std::to_string(static_cast<int>(from)) + " to " +
                   std::to_string(static_cast<int>(to)));
      const Stop left{204, 0.1f}, right{204, 0.14f};
      mode = to;
      before.reset();
      const auto expected = picture(kind, left, right, false, way.look);
      before = from;
      ASSERT_FALSE(expected.empty());
      EXPECT_EQ(picture(kind, left, right, false, way.look), expected);
    }
}
