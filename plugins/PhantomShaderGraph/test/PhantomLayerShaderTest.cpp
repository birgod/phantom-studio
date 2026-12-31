#include <PhEngine.hpp>
#include <animation/PhAnimationClip.hpp>
#include <animation/PhTimeline.hpp>
#include <asset/PhAsset.hpp>
#include <asset/PhAssetServer.hpp>
#include <asset/preview/PhLayerShaderPreviewProvider.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhLease.hpp>
#include <core/PhProviderServer.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <plugin/PhPluginManifest.hpp>
#include <plugin/PhProjectExport.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <render/PhColorLut.hpp>
#include <render/PhGraphMaterial2d.hpp>
#include <render/PhGraphPasses.hpp>
#include <resource/color/PhColorLutResource.hpp>
#include <resource/graph/PhGlslShaderResource.hpp>
#include <resource/graph/PhLayerShaderResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/PhSceneColorMode.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhLayerShaderPreview.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/PhSceneCompositeArchive.hpp>
#include <scene/composite/components/PhCanvasEffectLayerComponent.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhGlowLayerComponent.hpp>
#include <scene/composite/components/PhRendererLayerComponent.hpp>
#include <scene/composite/components/PhShaderGraphLayerComponent.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>
#include <scene/composite/components/PhSpriteLayerComponent.hpp>
#include <scene/composite/components/PhTextureProvider2d.hpp>
#include <scene/composite/components/PhTimelineLayerComponent.hpp>
#include "PhShaderCodeNode.hpp"
#include "PhShaderColorNodes.hpp"
#include "PhShaderCompositingNodes.hpp"
#include "PhShaderEffectNodes.hpp"
#include "PhShaderFluidNodes.hpp"
#include "PhShaderGraphTesting.hpp"
#include "PhShaderHistoryNodes.hpp"
#include "PhShaderInputNodes.hpp"
#include "PhShaderLayerNodes.hpp"
#include "PhShaderMathNodes.hpp"
#include "PhShaderSurfaceNode.hpp"
#include "PhShaderTextureNodes.hpp"
#include "PhShaderUvNodes.hpp"
#include "PhShaderVectorNodes.hpp"
#include <PhProject.hpp>

#include <algorithm>
#include <array>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <fstream>
#include <functional>
#include <future>
#include <map>
#include <memory>
#include <utility>
#include <vector>

#include "../../../engine/test/gpu/PhCanvasPixels.hpp"
#include <Eigen/Core>
#include <gtest/gtest.h>

using namespace std::chrono_literals;

namespace {

constexpr const char *kFamily = PhLayerShaderResource::kFamily;

struct LayerDrawing : Drawing {
  PhShaderLayerOutputNode *output = nullptr;
  LayerDrawing() : Drawing(kFamily) { output = add<PhShaderLayerOutputNode>(); }
};

bool isOffered(const PhGraph &graph, const std::string &name) {
  return std::ranges::count(graph.nodeTypeNames(), name) == 1;
}

} // namespace

// ── The graph ────────────────────────────────────────────────────────────────

TEST(PhLayerShaderNodes, AreThoseOfTheGraphsKind) {
  const LayerDrawing layer;
  const Drawing surface;
  for (const char *both :
       {"ShaderColorNode",        "ShaderNoiseNode",
        "ShaderTextureNode",      "ShaderMathNode",
        "ShaderGradientNode",     "ShaderRotateUvNode",
        "ShaderPolarNode",        "ShaderMosaicNode",
        "ShaderHsvNode",          "ShaderCodeNode",
        "ShaderBlendNode",        "ShaderChromaKeyNode",
        "ShaderLumaKeyNode",      "ShaderPixelWidthNode",
        "ShaderTwirlNode",        "ShaderSpherizeNode",
        "ShaderKaleidoscopeNode", "ShaderRippleNode",
        "ShaderTilesNode",        "ShaderTruchetNode",
        "ShaderContrastNode",     "ShaderChannelMixerNode",
        "ShaderWhiteBalanceNode", "ShaderColorTemperatureNode",
        "ShaderColorCurvesNode",  "ShaderTurnNode",
        "ShaderLutNode"}) {
    EXPECT_TRUE(isOffered(layer.graph, both)) << both;
    EXPECT_TRUE(isOffered(surface.graph, both)) << both;
  }
  for (const char *layers :
       {"ShaderLayerOutputNode",  "ShaderPictureNode",
        "ShaderLayerInfoNode",    "ShaderBlurNode",
        "ShaderPassNode",         "ShaderSampleNode",
        "ShaderGaussianBlurNode", "ShaderFeedbackNode",
        "ShaderFrameTimeNode",    "ShaderDisplaceNode",
        "ShaderEdgeNode",         "ShaderSharpenNode",
        "ShaderBilateralNode",    "ShaderKuwaharaNode",
        "ShaderRgbShiftNode",     "ShaderHalftoneNode",
        "ShaderVhsNode",          "ShaderTrailNode",
        "ShaderCrtNode",          "ShaderPixelSortNode",
        "ShaderFlowNode",         "ShaderDirectionalBlurNode",
        "ShaderRadialBlurNode",   "ShaderTiltShiftNode",
        "ShaderPosterizeNode",    "ShaderPictureMosaicNode",
        "ShaderDelayNode",        "ShaderSlitScanNode",
        "ShaderFluidNode",        "ShaderCarryNode",
        "ShaderDatamoshNode",     "ShaderGrowNode",
        "ShaderMedianNode",       "ShaderStreaksNode",
        "ShaderBlockGlitchNode",  "ShaderLensFlareNode"}) {
    EXPECT_TRUE(isOffered(layer.graph, layers)) << layers;
    EXPECT_FALSE(isOffered(surface.graph, layers)) << layers;
  }
  for (const char *surfaces :
       {"ShaderSurfaceNode", "ShaderGeometryNode", "ShaderCameraNode",
        "ShaderFresnelNode", "ShaderNormalMapNode"}) {
    EXPECT_FALSE(isOffered(layer.graph, surfaces)) << surfaces;
    EXPECT_TRUE(isOffered(surface.graph, surfaces)) << surfaces;
  }
  EXPECT_FALSE(isOffered(PhGraph(), "ShaderPictureNode"));
}

// A node has properties of its own (its name, its place on the canvas): one of
// the same name is set in the editor and lost in the file.
TEST(PhLayerShaderNodes, NameNothingWhatEveryNodeHasAlready) {
  PhTypeInfo *base = PhTypeRegistry::getType<PhGraphNode>();
  const auto types = PhTypeRegistry::getAllDerivedTypes(
      PhTypeRegistry::getType<PhShaderNode>());
  ASSERT_GT(types.size(), 30u);
  for (const PhTypeInfo *type : types)
    for (const PhPropertyInfo &property : type->properties())
      EXPECT_FALSE(base->findProperty(property.name()))
          << type->name() << "." << property.name();
}

TEST(PhLayerShaderWriter, AsksForALayerOutput) {
  Drawing drawing(kFamily);
  drawing.add<PhShaderSurfaceNode>(); // pasted: another kind of graph's
  const auto source = written(drawing);
  ASSERT_EQ(source.issues.size(), 1u);
  EXPECT_NE(source.issues[0].message.find("Layer Output"), std::string::npos);
}

TEST(PhLayerShaderWriter, NamesANodeOfAnotherKindOfGraph) {
  LayerDrawing drawing;
  auto *geometry = drawing.add<PhShaderGeometryNode>();
  drawing.wire(geometry, "normal", drawing.output, "color");
  const auto source = written(drawing);
  ASSERT_EQ(source.issues.size(), 1u);
  EXPECT_EQ(source.issues[0].node, geometry->id());
}

// The picture's sampler is declared only when it is read: how many there are is
// a part of the pipeline.
TEST(PhLayerShaderWriter, SaysWhetherThePictureIsRead) {
  LayerDrawing drawing;
  EXPECT_FALSE(written(drawing).program.usesPicture);
  auto *picture = drawing.add<PhShaderPictureNode>();
  EXPECT_FALSE(written(drawing).program.usesPicture) << "of no use there";
  drawing.wire(picture, "color", drawing.output, "color");
  const auto source = written(drawing);
  EXPECT_TRUE(source.program.usesPicture);
  EXPECT_EQ(source.program.shading, PhShaderGraphProgram::Shading::Layer);
}

// A blur is a copy of the layer's picture, one way and the other; the layer's
// own shader only reads the last.
TEST(PhLayerShaderWriter, WhatABlurDrawsComesBeforeTheLayer) {
  LayerDrawing drawing;
  auto *blur = drawing.add<PhShaderGaussianBlurNode>();
  blur->setResolution(PhShaderResolution::Half);
  auto *read = drawing.add<PhShaderSampleNode>();
  drawing.wire(blur, "picture", read, "picture");
  drawing.wire(read, "color", drawing.output, "color");
  const auto source = written(drawing);
  ASSERT_TRUE(source.issues.empty()) << text(source.issues);
  const auto &program = source.program;
  EXPECT_TRUE(program.usesPicture);
  EXPECT_FALSE(program.reads.picture);
  EXPECT_EQ(program.reads.passes, std::vector<size_t>{2});
  ASSERT_EQ(program.passes.size(), 3u);
  ASSERT_EQ(source.passes.size(), 3u);
  EXPECT_TRUE(program.passes[0].reads.picture);
  EXPECT_TRUE(program.passes[0].mipmaps);
  EXPECT_EQ(program.passes[0].divisor, 1);
  for (const size_t way : {1, 2}) {
    EXPECT_FALSE(program.passes[way].reads.picture);
    EXPECT_EQ(program.passes[way].reads.passes, std::vector<size_t>{way - 1});
    EXPECT_EQ(program.passes[way].divisor, 2);
    EXPECT_FALSE(program.passes[way].mipmaps);
  }

  // Another radius is no other copy: its shader is not compiled again.
  blur->setRadius(5.0f);
  const auto changed = written(drawing);
  EXPECT_EQ(changed.passes[0].code, source.passes[0].code);
  EXPECT_NE(changed.passes[1].code, source.passes[1].code);
}

TEST(PhLayerShaderWriter, APictureIsDrawnOnceHoweverManyReadIt) {
  LayerDrawing drawing;
  auto *pass = drawing.add<PhShaderPassNode>();
  auto *sum = drawing.add<PhShaderMathNode>();
  for (const char *input : {"a", "b"}) {
    auto *read = drawing.add<PhShaderSampleNode>();
    drawing.wire(pass, "picture", read, "picture");
    drawing.wire(read, "color", sum, input);
  }
  drawing.wire(sum, "out", drawing.output, "color");
  const auto source = written(drawing);
  EXPECT_EQ(source.program.passes.size(), 1u);
  EXPECT_EQ(source.program.reads.passes, std::vector<size_t>{0});
}

TEST(PhLayerShaderWriter, NamesANodeThatReadsItsOwnPicture) {
  LayerDrawing drawing;
  auto *read = drawing.add<PhShaderSampleNode>();
  auto *pass = drawing.add<PhShaderPassNode>();
  auto *blur = drawing.add<PhShaderGaussianBlurNode>();
  drawing.wire(read, "color", pass, "color");
  drawing.wire(pass, "picture", blur, "picture");
  drawing.wire(blur, "picture", read, "picture");
  drawing.wire(read, "color", drawing.output, "color");
  const auto source = written(drawing);
  ASSERT_EQ(source.issues.size(), 1u) << text(source.issues);
  EXPECT_EQ(source.issues[0].node, read->id());
  EXPECT_NE(source.issues[0].message.find("circle"), std::string::npos);
  EXPECT_TRUE(source.code.empty());
}

// A pass made of what it was itself: the loop is one from frame to frame.
TEST(PhLayerShaderWriter, AFeedbackIsThePassAFrameEarlier) {
  LayerDrawing drawing;
  auto *pass = drawing.add<PhShaderPassNode>();
  pass->setResolution(PhShaderResolution::Half);
  auto *back = drawing.add<PhShaderFeedbackNode>();
  auto *read = drawing.add<PhShaderSampleNode>();
  auto *shown = drawing.add<PhShaderSampleNode>();
  drawing.wire(pass, "picture", back, "picture");
  drawing.wire(back, "picture", read, "picture");
  drawing.wire(read, "color", pass, "color");
  drawing.wire(pass, "picture", shown, "picture");
  drawing.wire(shown, "color", drawing.output, "color");
  const auto source = written(drawing);
  ASSERT_TRUE(source.issues.empty()) << text(source.issues);
  const auto &program = source.program;
  ASSERT_EQ(program.passes.size(), 1u) << "it takes no pass of its own";
  EXPECT_TRUE(program.passes[0].kept);
  EXPECT_EQ(program.passes[0].divisor, 2);
  EXPECT_TRUE(program.passes[0].reads.passes.empty());
  EXPECT_EQ(program.passes[0].reads.previous, std::vector<size_t>{0});
  EXPECT_EQ(program.reads.passes, std::vector<size_t>{0});
  EXPECT_TRUE(program.reads.previous.empty());
  EXPECT_TRUE(program.usesTime) << "it goes on though nothing is changed";
}

// What is read of an earlier frame is drawn, though this frame has no use for
// it; one that is blurred is kept with its smaller levels, and numbers stay
// numbers through it all.
TEST(PhLayerShaderWriter, AFeedbackHasItsPictureDrawn) {
  LayerDrawing drawing;
  auto *pass = drawing.add<PhShaderPassNode>();
  pass->setContent(PhShaderPassNode::Content::Data);
  auto *back = drawing.add<PhShaderFeedbackNode>();
  auto *blur = drawing.add<PhShaderGaussianBlurNode>();
  auto *read = drawing.add<PhShaderSampleNode>();
  drawing.wire(pass, "picture", back, "picture");
  drawing.wire(back, "picture", blur, "picture");
  drawing.wire(blur, "picture", read, "picture");
  drawing.wire(read, "color", drawing.output, "color");
  const auto source = written(drawing);
  ASSERT_TRUE(source.issues.empty()) << text(source.issues);
  const auto &passes = source.program.passes;
  ASSERT_EQ(passes.size(), 3u);
  EXPECT_EQ(passes[0].reads.previous, std::vector<size_t>{2});
  EXPECT_TRUE(passes[2].kept);
  EXPECT_TRUE(passes[2].mipmaps);
  for (const auto &each : passes)
    EXPECT_TRUE(each.data);
  EXPECT_EQ(source.code.find("phGraphTake"), std::string::npos);
}

// Two in a row are two frames; the layer's own picture has frames too.
TEST(PhLayerShaderWriter, FeedbacksAddUp) {
  LayerDrawing drawing;
  auto *once = drawing.add<PhShaderFeedbackNode>();
  auto *twice = drawing.add<PhShaderFeedbackNode>();
  auto *read = drawing.add<PhShaderSampleNode>();
  drawing.wire(once, "picture", twice, "picture");
  drawing.wire(twice, "picture", read, "picture");
  drawing.wire(read, "color", drawing.output, "color");
  const auto source = written(drawing);
  ASSERT_TRUE(source.issues.empty()) << text(source.issues);
  const auto &program = source.program;
  ASSERT_EQ(program.passes.size(), 2u);
  EXPECT_TRUE(program.passes[0].reads.picture);
  EXPECT_EQ(program.passes[1].reads.previous, std::vector<size_t>{0});
  EXPECT_EQ(program.reads.previous, std::vector<size_t>{1});
}

TEST(PhLayerShaderWriter, NamesAFeedbackOfNothingButItself) {
  LayerDrawing drawing;
  auto *once = drawing.add<PhShaderFeedbackNode>();
  auto *twice = drawing.add<PhShaderFeedbackNode>();
  auto *read = drawing.add<PhShaderSampleNode>();
  drawing.wire(once, "picture", twice, "picture");
  drawing.wire(twice, "picture", once, "picture");
  drawing.wire(twice, "picture", read, "picture");
  drawing.wire(read, "color", drawing.output, "color");
  const auto source = written(drawing);
  ASSERT_EQ(source.issues.size(), 1u) << text(source.issues);
  EXPECT_TRUE(source.issues[0].node == once->id() ||
              source.issues[0].node == twice->id());
  EXPECT_NE(source.issues[0].message.find("Pass"), std::string::npos);
}

TEST(PhLayerShaderWriter, HasAnEndToItsPasses) {
  LayerDrawing drawing;
  PhGraphNode *before = drawing.add<PhShaderPassNode>();
  for (int i = 0; i < 16; ++i) {
    auto *blur = drawing.add<PhShaderGaussianBlurNode>();
    drawing.wire(before, "picture", blur, "picture");
    before = blur;
  }
  auto *read = drawing.add<PhShaderSampleNode>();
  drawing.wire(before, "picture", read, "picture");
  drawing.wire(read, "color", drawing.output, "color");
  const auto source = written(drawing);
  ASSERT_EQ(source.issues.size(), 1u) << text(source.issues);
  EXPECT_EQ(source.issues[0].node, before->id());
}

// Many textures, a few at a time: the limit is of one shader.
TEST(PhLayerShaderWriter, APassReadsTexturesOfItsOwn) {
  LayerDrawing drawing;
  PhGraphNode *total = nullptr;
  for (int half = 0; half < 2; ++half) {
    PhGraphNode *sum = nullptr;
    for (int i = 0; i < 10; ++i) {
      auto *texture = drawing.add<PhShaderTextureNode>();
      texture->setTexture("t" + std::to_string(half * 10 + i));
      auto *add = drawing.add<PhShaderMathNode>();
      drawing.wire(texture, "color", add, "a");
      if (sum)
        drawing.wire(sum, "out", add, "b");
      sum = add;
    }
    auto *pass = drawing.add<PhShaderPassNode>();
    drawing.wire(sum, "out", pass, "color");
    auto *read = drawing.add<PhShaderSampleNode>();
    drawing.wire(pass, "picture", read, "picture");
    auto *add = drawing.add<PhShaderMathNode>();
    drawing.wire(read, "color", add, "a");
    if (total)
      drawing.wire(total, "out", add, "b");
    total = add;
  }
  drawing.wire(total, "out", drawing.output, "color");
  const auto source = written(drawing);
  ASSERT_TRUE(source.issues.empty()) << text(source.issues);
  EXPECT_EQ(source.program.textures.size(), 20u);
  EXPECT_EQ(source.program.passes[0].reads.textures.size(), 10u);
  EXPECT_EQ(source.program.passes[1].reads.textures.size(), 10u);
  EXPECT_TRUE(source.program.reads.textures.empty());
}

TEST(PhLayerShaderCross, EveryNodeCompiles) {
  const PhShaderCross compiler{bundle()};
  ASSERT_TRUE(compiler.isAvailable()) << bundle();
  const TempProject project;
  std::vector<std::pair<std::string, std::future<std::string>>> running;
  for (const std::string &name : LayerDrawing().graph.nodeTypeNames()) {
    // A comment, a group: nothing of its own to compile.
    if (!name.starts_with("Shader"))
      continue;
    if (name == "ShaderLayerOutputNode")
      continue;
    for (const bool wired : {false, true}) {
      LayerDrawing drawing;
      auto *node = drawing.graph.createNode(name);
      ASSERT_TRUE(node) << name;
      if (wired) {
        auto *source = drawing.add<PhShaderColorNode>();
        auto *pass = drawing.add<PhShaderPassNode>();
        drawing.wire(source, "color", pass, "color");
        for (auto *port : node->inputs())
          if (port->dataType() == kPhShaderPicture)
            drawing.wire(pass, "picture", node, port->name().c_str());
          else
            drawing.wire(source, "color", node, port->name().c_str());
      }
      // All of its outputs are read: added up.
      PhGraphNode *sum = nullptr;
      for (auto *port : node->outputs()) {
        auto *add = drawing.add<PhShaderMathNode>();
        if (port->dataType() == kPhShaderPicture) {
          auto *read = drawing.add<PhShaderSampleNode>();
          drawing.wire(node, port->name().c_str(), read, "picture");
          drawing.wire(read, "color", add, "a");
        } else {
          drawing.wire(node, port->name().c_str(), add, "a");
        }
        if (sum)
          drawing.wire(sum, "out", add, "b");
        sum = add;
      }
      drawing.wire(sum, "out", drawing.output, "color");
      running.emplace_back(
          name + (wired ? " wired" : " unwired"),
          std::async(std::launch::async, [&compiler, &project,
                                          model = drawing.model()] {
            return text(compiled(compiler, model, kFamily, project.path));
          }));
      // A few at once: each is a program of its own.
      if (running.size() >= 8)
        running[running.size() - 8].second.wait();
    }
  }
  ASSERT_GE(running.size(), 20u);
  for (auto &[label, result] : running)
    EXPECT_EQ(result.get(), "") << label;
}

// ── Drawing with it ──────────────────────────────────────────────────────────

namespace {

constexpr int kPicture = 4; // texels a side
constexpr int kSize = 64;

// No two texels alike, half of them see-through.
std::shared_ptr<PhImageTextureResource> pictureTexture() {
  auto image =
      std::make_shared<PhImage>(kPicture, kPicture, PhPixelFormat::RGBA8);
  for (int y = 0; y < kPicture; ++y)
    for (int x = 0; x < kPicture; ++x)
      image->setPixel(x, y,
                      PhColor(0.2f + 0.2f * static_cast<float>(x),
                              0.2f + 0.2f * static_cast<float>(y), 0.5f,
                              (x + y) % 2 ? 0.5f : 1.0f));
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setMinFilter(PhTextureFilter::Nearest);
  texture->setMagFilter(PhTextureFilter::Nearest);
  texture->pushImage(std::move(image));
  texture->update();
  return texture;
}

std::shared_ptr<PhImageTextureResource> flatTexture(const PhColor &color) {
  auto image = std::make_shared<PhImage>(1, 1, PhPixelFormat::RGBA8);
  image->setPixel(0, 0, color);
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->pushImage(std::move(image));
  texture->update();
  return texture;
}

// A layer on a black canvas, drawn with a graph.
class PhLayerShaderRender : public ::testing::Test {
protected:
  static bool _engineReady;
  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
    if (_engineReady)
      PhEngine::instance()
          .getSubsystem<PhProviderServer>()
          .add<PhShaderGraphCompiler>(
              std::make_shared<PhShaderCross>(bundle()));
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }

  TempProject project;
  PhSceneComposite scene;
  PhCanvasLayerComponent *canvas = nullptr;
  PhLayer *layer = nullptr;
  PhRendererLayerComponent *renderer = nullptr;
  std::shared_ptr<PhSpriteLayerComponent> sprite;
  std::shared_ptr<PhShaderGraphLayerComponent> drawn;
  std::shared_ptr<PhLayerShaderResource> graph;

  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    const PhVector2f size(kSize, kSize);
    auto *canvasLayer =
        scene.rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
    canvasLayer->setSize(size);
    auto canvasComponent = std::make_shared<PhCanvasLayerComponent>();
    canvasComponent->setBackgroundColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    canvas = canvasComponent.get();
    canvasLayer->addComponent(std::move(canvasComponent));

    layer = canvasLayer->addChild(std::make_unique<PhLayer>("Layer"));
    layer->setSize(size);
    auto rendererComponent = std::make_shared<PhRendererLayerComponent>();
    renderer = rendererComponent.get();
    layer->addComponent(std::move(rendererComponent));

    graph = std::make_shared<PhLayerShaderResource>();
    drawn = std::make_shared<PhShaderGraphLayerComponent>();
    drawn->setGraph(PhRef<PhLayerShaderResource>(graph));
    layer->addComponent(drawn);
  }

  // The upper half of the canvas.
  void makeWide() {
    layer->setSize({static_cast<float>(kSize), kSize / 2.0f});
    layer->setPosition({0.0f, kSize / 4.0f});
  }

  void addPicture() {
    sprite = std::make_shared<PhSpriteLayerComponent>();
    sprite->setTexture(PhRef<PhTextureResource>(pictureTexture()));
    layer->addComponent(sprite);
  }

  void show(const Drawing &drawing) {
    graph->setModel(drawing.model());
    ASSERT_TRUE(graph->waitBuilt(30s));
    ASSERT_TRUE(graph->program()) << graph->status().message;
    ASSERT_TRUE(graph->issues().empty()) << text(graph->issues());
  }

  // What is on the canvas, texel for texel: light as it is stored, a signal in
  // 8 bits.
  PhByteArray stored() {
    scene.beginRenderEpoch();
    int width = 0, height = 0;
    auto texture = canvas->renderToTexture(width, height);
    auto &gpu = PhEngine::instance().getSubsystem<PhGpuServer>();
    if (!texture) {
      ADD_FAILURE() << "nothing rendered";
      return {};
    }
    auto cb = gpu.device()->acquireCommandBuffer();
    const bool isLight = phHoldsLinearLight(texture->format());
    std::vector<uint8_t> bytes(static_cast<size_t>(width) * height *
                               (isLight ? 8 : 4));
    EXPECT_TRUE(isLight ? texture->download(*cb, bytes.data())
                        : phDownload8Bits(*cb, *texture, bytes.data()));
    cb->submit(/*waitForIdle=*/true);
    return PhByteArray(bytes.data(), bytes.size());
  }
  PhImage picture() {
    const PhByteArray bytes = stored();
    PhImage image(kSize, kSize, PhImage::Format::RGBA8);
    EXPECT_EQ(bytes.size(), static_cast<size_t>(kSize * kSize * 4));
    if (bytes.size() == static_cast<size_t>(kSize * kSize * 4))
      std::copy_n(bytes.data(), bytes.size(), image.data());
    return image;
  }
  PhColor center() { return picture().getPixel(kSize / 2, kSize / 2); }

  // The furthest any stored number is from the other's; half floats are
  // compared as the numbers their bits count up to.
  static int furthest(const PhByteArray &a, const PhByteArray &b, bool half) {
    if (a.size() != b.size() || a.size() == 0)
      return -1;
    int most = 0;
    const size_t step = half ? 2 : 1;
    for (size_t i = 0; i + step <= a.size(); i += step) {
      const auto number = [&](const PhByteArray &bytes) {
        return half ? bytes.data()[i] | bytes.data()[i + 1] << 8
                    : static_cast<int>(bytes.data()[i]);
      };
      most = std::max(most, std::abs(number(a) - number(b)));
    }
    return most;
  }
};

bool PhLayerShaderRender::_engineReady = false;

#define EXPECT_COLOR(actual, red, green, blue)                                 \
  do {                                                                         \
    const PhColor c = actual;                                                  \
    EXPECT_NEAR(c.r, red, 0.01f);                                              \
    EXPECT_NEAR(c.g, green, 0.01f);                                            \
    EXPECT_NEAR(c.b, blue, 0.01f);                                             \
  } while (0)

} // namespace

// What a new layer shader is: the layer as it is without one, whatever part of
// the picture it shows, however it is tinted and blended, on either canvas.
TEST_F(PhLayerShaderRender, ANewOneChangesNothing) {
  addPicture();
  const std::string file = PhFilePath::toUtf8(project.path / "New.layershader");
  std::ofstream(PhFilePath::fromUtf8(file))
      << PhLayerShaderResource::newFile("");
  ASSERT_TRUE(graph->loadSource(file));
  graph->load();
  ASSERT_TRUE(graph->waitBuilt(30s));
  ASSERT_TRUE(graph->program()) << graph->status().message;
  EXPECT_TRUE(graph->program()->usesPicture);

  for (const auto mode : {PhSceneColorMode::Sdr, PhSceneColorMode::Hdr}) {
    scene.setColorMode(mode);
    for (const auto blend : {PhBlendMode2d::Normal, PhBlendMode2d::Additive,
                             PhBlendMode2d::Multiply})
      for (const bool altered : {false, true}) {
        renderer->setBlendMode(blend);
        renderer->setTint(altered ? PhColor(0.5f, 0.75f, 1.0f, 0.8f)
                                  : PhColor(1.0f, 1.0f, 1.0f, 1.0f));
        layer->setOpacity(altered ? 0.5f : 1.0f);
        sprite->setFlipHorizontal(altered);
        sprite->setCropLeft(altered ? 0.25f : 0.0f);
        drawn->setEnabled(false);
        const PhByteArray without = stored();
        drawn->setEnabled(true);
        const PhByteArray with = stored();
        const bool half = mode == PhSceneColorMode::Hdr;
        const int most = furthest(without, with, half);
        EXPECT_GE(most, 0);
        // A linear canvas is reached by the way of the signal and back.
        EXPECT_LE(most, half ? 2 : 0)
            << "blend " << static_cast<int>(blend) << " altered " << altered;
      }
  }
}

TEST_F(PhLayerShaderRender, AColorComesOutAsItWasChosen) {
  LayerDrawing drawing;
  drawing.output->setColor(PhColor(0.8f, 0.4f, 0.2f, 1.0f));
  show(drawing);
  EXPECT_COLOR(center(), 0.8f, 0.4f, 0.2f);
  drawing.output->setOpacity(0.5f);
  show(drawing);
  EXPECT_COLOR(center(), 0.4f, 0.2f, 0.1f);
}

TEST_F(PhLayerShaderRender, TimeIsTheScenes) {
  LayerDrawing drawing;
  drawing.wire(drawing.add<PhShaderTimeNode>(), "sine", drawing.output,
               "opacity");
  drawing.output->setColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  show(drawing);
  // An hour is where the shader's own clock starts over.
  for (const double time : {0.0, 0.5, 1.2, 3600.5}) {
    scene.advanceContent(time);
    const float level = static_cast<float>(std::sin(std::fmod(time, 3600.0)));
    EXPECT_COLOR(center(), level, level, level);
  }
}

// Its own UV, from the top left, whatever part of the picture it shows and
// whichever way round.
TEST_F(PhLayerShaderRender, UvIsTheLayersOwn) {
  addPicture();
  sprite->setCropLeft(0.5f);
  sprite->setCropTop(0.25f);
  sprite->setFlipHorizontal(true);
  sprite->setFlipVertical(true);
  LayerDrawing drawing;
  auto *uv = drawing.add<PhShaderUvNode>();
  drawing.wire(uv, "uv", drawing.output, "color");
  show(drawing);
  const PhImage image = picture();
  const auto expect = [&](int x, int y) {
    EXPECT_COLOR(image.getPixel(x, y), (x + 0.5f) / kSize, (y + 0.5f) / kSize,
                 0.0f);
  };
  expect(1, 2);
  expect(kSize - 2, 5);
  expect(20, kSize - 3);

  // The picture read there is the picture read by itself.
  LayerDrawing itself, there;
  auto *plain = itself.add<PhShaderPictureNode>();
  itself.wire(plain, "color", itself.output, "color");
  show(itself);
  const PhByteArray expected = stored();
  auto *read = there.add<PhShaderPictureNode>();
  there.wire(there.add<PhShaderUvNode>(), "uv", read, "uv");
  there.wire(read, "color", there.output, "color");
  show(there);
  EXPECT_LE(furthest(expected, stored(), false), 1);
}

// An image repeats when it is read past its edge; a layer's picture does not,
// nor does its last texel take from the first.
TEST_F(PhLayerShaderRender, PastItsEdgeThePictureGoesOn) {
  addPicture();
  auto image = std::make_shared<PhImage>(4, 1, PhPixelFormat::RGBA8);
  for (int x = 0; x < 4; ++x)
    image->setPixel(x, 0, PhColor(x < 2 ? 0.8f : 0.0f, 0.0f, 0.6f, 1.0f));
  auto halves = std::make_shared<PhImageTextureResource>();
  halves->pushImage(std::move(image));
  halves->update();
  sprite->setTexture(PhRef<PhTextureResource>(halves));
  LayerDrawing drawing;
  auto *uv = drawing.add<PhShaderUvNode>();
  uv->setTiling({3.0f, 3.0f});
  uv->setOffset({-1.0f, -1.0f});
  auto *read = drawing.add<PhShaderPictureNode>();
  drawing.wire(uv, "uv", read, "uv");
  drawing.wire(read, "color", drawing.output, "color");
  show(drawing);
  const PhImage shown = picture();
  for (const int x : {0, 10, 21, 22})
    EXPECT_COLOR(shown.getPixel(x, 5), 0.8f, 0.0f, 0.6f);
  for (const int x : {41, 42, 50, 63})
    EXPECT_COLOR(shown.getPixel(x, 60), 0.0f, 0.0f, 0.6f);
}

TEST_F(PhLayerShaderRender, KnowsHowLargeTheLayerIs) {
  layer->setSize({static_cast<float>(kSize), kSize / 2.0f});
  LayerDrawing drawing;
  auto *info = drawing.add<PhShaderLayerInfoNode>();
  auto *part = drawing.add<PhShaderMathNode>();
  part->setOperation(PhShaderMathNode::Operation::Divide); // divide
  drawing.wire(info, "size", part, "a");
  part->setProperty("b", PhVariant(100.0));
  drawing.wire(part, "out", drawing.output, "color");
  show(drawing);
  EXPECT_COLOR(center(), 0.64f, 0.32f, 0.0f);

  LayerDrawing aspect;
  auto *again = aspect.add<PhShaderLayerInfoNode>();
  auto *quarter = aspect.add<PhShaderMathNode>();
  quarter->setOperation(PhShaderMathNode::Operation::Divide);
  quarter->setProperty("b", PhVariant(4.0));
  aspect.wire(again, "aspect", quarter, "a");
  aspect.wire(quarter, "out", aspect.output, "color");
  show(aspect);
  EXPECT_COLOR(center(), 0.5f, 0.5f, 0.5f);
}

// A line at a slant is as wide as an upright one.
TEST_F(PhLayerShaderRender, KnowsHowWideAPixelIs) {
  const auto shown = [&](bool wired, bool slanted) {
    LayerDrawing drawing;
    auto *width = drawing.add<PhShaderPixelWidthNode>();
    if (wired) {
      auto *split = drawing.add<PhShaderSplitNode>();
      drawing.wire(drawing.add<PhShaderUvNode>(), "uv", split, "in");
      auto *sum = drawing.add<PhShaderMathNode>();
      sum->setOperation(PhShaderMathNode::Operation::Add);
      drawing.wire(split, "x", sum, "a");
      if (slanted)
        drawing.wire(split, "y", sum, "b");
      drawing.wire(sum, "out", width, "in");
    }
    auto *times = drawing.add<PhShaderMathNode>();
    times->setProperty("b", PhVariant(kSize / 2.0));
    drawing.wire(width, "out", times, "a");
    drawing.wire(times, "out", drawing.output, "color");
    show(drawing);
    return center();
  };
  EXPECT_COLOR(shown(false, false), 0.5f, 0.5f, 0.5f);
  EXPECT_COLOR(shown(true, false), 0.5f, 0.5f, 0.5f);
  EXPECT_COLOR(shown(true, true), 0.707f, 0.707f, 0.707f);
}

TEST_F(PhLayerShaderRender, ALayerSetsItsOwnValuesAndTextures) {
  LayerDrawing drawing;
  auto *color = drawing.add<PhShaderColorNode>();
  color->setParameter("tint");
  color->setValue(PhColor(1.0f, 0.5f, 0.25f, 1.0f));
  auto *texture = drawing.add<PhShaderTextureNode>();
  texture->setTexture("pattern");
  auto *times = drawing.add<PhShaderMathNode>();
  times->setOperation(PhShaderMathNode::Operation::Multiply); // multiply
  drawing.wire(color, "color", times, "a");
  drawing.wire(texture, "color", times, "b");
  drawing.wire(times, "out", drawing.output, "color");
  show(drawing);
  const auto program = graph->program();
  EXPECT_EQ(drawn->textures().count("pattern"), 1u);
  EXPECT_COLOR(center(), 1.0f, 0.5f, 0.25f);

  auto numbers = std::make_shared<std::vector<PhVariant>>(
      std::vector<PhVariant>{0.5, 1.0, 1.0, 1.0});
  drawn->setValue("tint", PhVariant(numbers));
  EXPECT_COLOR(center(), 0.5f, 1.0f, 1.0f);
  drawn->setTexture("pattern", flatTexture(PhColor(0.6f, 0.4f, 0.2f, 1.0f)));
  EXPECT_COLOR(center(), 0.3f, 0.4f, 0.2f);
  EXPECT_EQ(graph->program(), program) << "nothing is compiled for it";
}

TEST_F(PhLayerShaderRender, ATimelineMovesItsValues) {
  LayerDrawing drawing;
  auto *color = drawing.add<PhShaderColorNode>();
  color->setParameter("tint");
  auto *amount = drawing.add<PhShaderFloatNode>();
  amount->setParameter("amount");
  drawing.wire(color, "color", drawing.output, "color");
  drawing.wire(amount, "out", drawing.output, "opacity");
  show(drawing);
  const auto program = graph->program();

  auto timeline = std::make_shared<PhTimelineLayerComponent>();
  timeline->setAutoPlay(false);
  PhTimeline tl;
  auto &track = tl.addTrack(PhTimelineTrackKind::Animation, "Layer");
  track.target = drawn->id();
  PhTimelineClip clip;
  const auto key = [&](const char *path, const char *type,
                       std::vector<std::pair<double, double>> channels) {
    auto &keyed = clip.animation.track(path, type);
    keyed.ensureChannels(channels.size());
    for (size_t i = 0; i < channels.size(); ++i) {
      keyed.channel(i).insertKey({0.0, channels[i].first, PhKeyInterp::Linear});
      keyed.channel(i).insertKey(
          {2.0, channels[i].second, PhKeyInterp::Linear});
    }
  };
  key("values[tint]", "Color", {{1, 0}, {0, 1}, {0.2, 0.2}, {1, 1}});
  key("values[amount]", "float", {{1.0, 0.0}});
  track.clips.push_back(clip);
  timeline->setTimeline(tl);
  layer->addComponent(timeline);
  const auto at = [&](double time) {
    timeline->setTime(time);
    timeline->evaluateNow();
    return center();
  };
  EXPECT_COLOR(at(0.0), 1.0f, 0.0f, 0.2f);
  EXPECT_COLOR(at(1.0), 0.25f, 0.25f, 0.1f);
  EXPECT_COLOR(at(1.5), 0.0625f, 0.1875f, 0.05f);
  EXPECT_EQ(graph->program(), program) << "nothing is compiled for it";
}

// A texture a layer sets is the same way up as the layer's own picture.
TEST_F(PhLayerShaderRender, ATextureIsTheRightWayUp) {
  addPicture();
  LayerDrawing own, set;
  own.wire(own.add<PhShaderPictureNode>(), "color", own.output, "color");
  show(own);
  const PhByteArray expected = stored();
  auto *texture = set.add<PhShaderTextureNode>();
  texture->setTexture("pattern");
  set.wire(texture, "color", set.output, "color");
  show(set);
  drawn->setTexture("pattern", pictureTexture());
  EXPECT_LE(furthest(expected, stored(), false), 1);
}

// A canvas's colours are kept multiplied by their alpha; the graph gets them as
// they are, from the layer's picture as from a texture.
TEST_F(PhLayerShaderRender, ACanvassColorsAreReadStraight) {
  struct Canvas : PhImageTextureResource {
    bool isPremultiplied() const override { return true; }
  };
  auto image = std::make_shared<PhImage>(1, 1, PhPixelFormat::RGBA8);
  image->setPixel(0, 0, PhColor(0.4f, 0.2f, 0.1f, 0.5f));
  auto half = std::make_shared<Canvas>();
  half->pushImage(image);
  half->update();

  LayerDrawing set;
  auto *texture = set.add<PhShaderTextureNode>();
  texture->setTexture("pattern");
  set.wire(texture, "color", set.output, "color");
  show(set);
  drawn->setTexture("pattern", half);
  EXPECT_COLOR(center(), 0.8f, 0.4f, 0.2f);

  addPicture();
  sprite->setTexture(PhRef<PhTextureResource>(half));
  LayerDrawing own;
  own.wire(own.add<PhShaderPictureNode>(), "color", own.output, "color");
  show(own);
  EXPECT_COLOR(center(), 0.8f, 0.4f, 0.2f);
}

// ── What the nodes of a picture do ───────────────────────────────────────────

TEST_F(PhLayerShaderRender, ItTurnsAsALayerDoes) {
  addPicture();
  drawn->setEnabled(false);
  const PhByteArray upright = stored();
  layer->setRotation(90.0f);
  const PhByteArray turned = stored();
  EXPECT_GT(furthest(upright, turned, false), 10);
  layer->setRotation(0.0f);
  drawn->setEnabled(true);

  LayerDrawing drawing;
  auto *rotate = drawing.add<PhShaderRotateUvNode>();
  rotate->setAngle(90.0f);
  auto *read = drawing.add<PhShaderPictureNode>();
  drawing.wire(rotate, "uv", read, "uv");
  drawing.wire(read, "color", drawing.output, "color");
  drawing.wire(read, "alpha", drawing.output, "opacity");
  show(drawing);
  EXPECT_LE(furthest(turned, stored(), false), 1);
}

// Round on a layer twice as wide as high, and there and back is where it was.
TEST_F(PhLayerShaderRender, PolarCoordinatesAreRoundOnAWideLayer) {
  makeWide();
  LayerDrawing drawing;
  auto *polar = drawing.add<PhShaderPolarNode>();
  drawing.wire(polar, "uv", drawing.output, "color");
  show(drawing);
  const PhImage image = picture();
  // The centre is at 32, 16, half the height is 16.
  const PhColor right = image.getPixel(40, 16);
  const PhColor below = image.getPixel(32, 24);
  EXPECT_NEAR(right.g, 8.5f / 16.0f, 0.01f);
  EXPECT_NEAR(below.g, right.g, 0.01f);
  EXPECT_NEAR(right.r, 0.99f, 0.01f);
  EXPECT_NEAR(below.r, 0.75f, 0.015f) << "counterclockwise";
  EXPECT_NEAR(image.getPixel(23, 16).r, 0.5f, 0.015f);

  LayerDrawing there;
  auto *to = there.add<PhShaderPolarNode>();
  auto *back = there.add<PhShaderPolarNode>();
  back->setConversion(PhShaderPolarNode::Conversion::FromPolar);
  there.wire(to, "uv", back, "uv");
  there.wire(back, "uv", there.output, "color");
  show(there);
  const PhImage again = picture();
  for (const auto &[x, y] : {std::pair{3, 4}, {50, 9}, {33, 30}})
    EXPECT_COLOR(again.getPixel(x, y), (x + 0.5f) / kSize,
                 (y + 0.5f) / (kSize / 2), 0.0f);
}

// Round on a layer twice as wide as high, and nothing beyond their reach.
TEST_F(PhLayerShaderRender, TwirlsAndBulgesAreRoundOnAWideLayer) {
  makeWide();
  // The centre at 32, 16; a distance of 1 is the height, which is 32.
  const auto expect = [&](const auto &source) {
    const PhImage image = picture();
    for (const auto &[x, y] : {std::pair{36, 18},
                               {33, 9},
                               {24, 16},
                               {41, 24},
                               {50, 16},
                               {10, 5},
                               {32, 1}}) {
      const PhVector2f off((x + 0.5f - 32.0f) / 32.0f,
                           (16.0f - y - 0.5f) / 32.0f);
      const PhVector2f from = source(off);
      SCOPED_TRACE(std::to_string(x) + ", " + std::to_string(y));
      EXPECT_COLOR(image.getPixel(x, y), 0.5f + from.x() * 0.5f,
                   0.5f - from.y(), 0.0f);
    }
  };
  constexpr float kReach = 0.4f;
  LayerDrawing drawing;
  auto *twirl = drawing.add<PhShaderTwirlNode>();
  twirl->setAngle(150.0f);
  twirl->setRadius(kReach);
  drawing.wire(twirl, "uv", drawing.output, "color");
  show(drawing);
  expect([](const PhVector2f &off) {
    const float left = std::max(0.0f, 1.0f - off.norm() / kReach);
    // What is seen there turned counterclockwise to come there.
    const float turn = -150.0f * left * left * 3.14159265f / 180.0f;
    return PhVector2f(off.x() * std::cos(turn) - off.y() * std::sin(turn),
                      off.x() * std::sin(turn) + off.y() * std::cos(turn));
  });

  // Rings: out by as much as the wave has it that far from the middle.
  auto *ripple = drawing.add<PhShaderRippleNode>();
  ripple->setAmount(0.03f);
  ripple->setWave(0.25f);
  ripple->setPhase(0.4f);
  drawing.wire(ripple, "uv", drawing.output, "color");
  show(drawing);
  expect([](const PhVector2f &off) {
    const float away = off.norm();
    return PhVector2f(
        off *
        (1.0f +
         0.03f * std::sin((away / 0.25f - 0.4f) * 2.0f * 3.14159265f) / away));
  });

  // Three slices of 60 degrees from 30 on, and their images.
  auto *mirrors = drawing.add<PhShaderKaleidoscopeNode>();
  mirrors->setSlices(3.0f);
  mirrors->setAngle(30.0f);
  drawing.wire(mirrors, "uv", drawing.output, "color");
  show(drawing);
  expect([](const PhVector2f &off) {
    constexpr float kDegrees = 180.0f / 3.14159265f;
    float turn = std::atan2(off.y(), off.x()) * kDegrees - 30.0f;
    turn -= std::floor(turn / 120.0f) * 120.0f;
    turn = (30.0f + std::min(turn, 120.0f - turn)) / kDegrees;
    return PhVector2f(off.norm() * std::cos(turn), off.norm() * std::sin(turn));
  });

  auto *ball = drawing.add<PhShaderSpherizeNode>();
  ball->setRadius(kReach);
  drawing.wire(ball, "uv", drawing.output, "color");
  for (const float amount : {1.0f, 0.5f, 0.0f, -1.0f}) {
    SCOPED_TRACE(amount);
    ball->setAmount(amount);
    show(drawing);
    expect([amount](const PhVector2f &off) -> PhVector2f {
      const float away = off.norm() / kReach;
      if (away >= 1.0f)
        return off;
      const float quarter = 1.57079633f;
      const float bent =
          amount > 0.0f ? std::asin(away) / quarter : std::sin(away * quarter);
      return off * (1.0f + (bent / away - 1.0f) * std::abs(amount));
    });
  }
}

// A layer's colours are as on screen, and light is worked out as light.
TEST_F(PhLayerShaderRender, AColorIsChangedAsItIsSeen) {
  LayerDrawing drawing;
  auto *contrast = drawing.add<PhShaderContrastNode>();
  contrast->setColor(PhColor(0.8f, 0.4f, 0.2f, 1.0f));
  contrast->setContrast(1.5f);
  drawing.wire(contrast, "color", drawing.output, "color");
  show(drawing);
  EXPECT_COLOR(center(), 0.95f, 0.35f, 0.05f);

  auto *mixer = drawing.add<PhShaderChannelMixerNode>();
  mixer->setColor(PhColor(0.8f, 0.4f, 0.2f, 1.0f));
  mixer->setRed({0.0f, 0.0f, 1.0f});
  mixer->setGreen({0.5f, 0.5f, 0.0f});
  drawing.wire(mixer, "color", drawing.output, "color");
  show(drawing);
  EXPECT_COLOR(center(), 0.2f, 0.6f, 0.2f);

  // As a surface has them (PhShaderToolsRender), seen on screen.
  auto *glow = drawing.add<PhShaderColorTemperatureNode>();
  glow->setTemperature(2700.0f);
  drawing.wire(glow, "color", drawing.output, "color");
  show(drawing);
  EXPECT_COLOR(center(), 1.0f, std::pow(0.4172f, 1.0f / 2.2f),
               std::pow(0.1f, 1.0f / 2.2f));
  auto *dim = drawing.add<PhShaderMathNode>();
  dim->setB(0.6f);
  drawing.wire(glow, "color", dim, "a");
  auto *balance = drawing.add<PhShaderWhiteBalanceNode>();
  balance->setTemperature(2700.0f);
  drawing.wire(dim, "out", balance, "color");
  drawing.wire(balance, "color", drawing.output, "color");
  show(drawing);
  const PhColor seen = center();
  EXPECT_GT(seen.r, 0.3f);
  EXPECT_NEAR(seen.g / seen.r, std::pow(0.9434f, 1.0f / 2.2f), 0.02f);
  EXPECT_NEAR(seen.b / seen.r, std::pow(0.9924f, 1.0f / 2.2f), 0.02f);
}

TEST_F(PhLayerShaderRender, AGradientGoesFromEdgeToEdge) {
  makeWide();
  const PhColor from(1.0f, 0.0f, 0.2f, 1.0f);
  const PhColor to(0.0f, 1.0f, 0.2f, 1.0f);
  const auto gradient = [&](PhShaderGradientNode::Shape shape, float angle) {
    LayerDrawing drawing;
    auto *node = drawing.add<PhShaderGradientNode>();
    node->setShape(shape);
    node->setFrom(from);
    node->setTo(to);
    node->setAngle(angle);
    drawing.wire(node, "color", drawing.output, "color");
    show(drawing);
    return picture();
  };
  using Shape = PhShaderGradientNode::Shape;
  const auto at = [](const PhImage &image, int x, int y, float amount) {
    EXPECT_COLOR(image.getPixel(x, y), 1.0f - amount, amount, 0.2f);
  };
  const PhImage across = gradient(Shape::Linear, 0.0f);
  at(across, 0, 5, 0.5f / 64);
  at(across, 48, 20, 48.5f / 64);
  const PhImage up = gradient(Shape::Linear, 90.0f);
  at(up, 7, 0, 31.5f / 32);
  at(up, 60, 24, 7.5f / 32);
  const PhImage aslant = gradient(Shape::Linear, 45.0f);
  at(aslant, 0, 31, 1.0f / 96);
  at(aslant, 63, 0, 95.0f / 96);
  at(aslant, 40, 20, 52.0f / 96);
  const PhImage round = gradient(Shape::Radial, 0.0f);
  at(round, 40, 16, 8.51f / 16);
  at(round, 32, 24, 8.51f / 16);
  at(round, 1, 1, 1.0f);
  const PhImage around = gradient(Shape::Angular, 90.0f);
  at(around, 23, 16, 0.25f);
  at(around, 32, 24, 0.51f);
}

TEST_F(PhLayerShaderRender, AColorIsChangedByItsHue) {
  addPicture();
  LayerDrawing plain;
  plain.wire(plain.add<PhShaderPictureNode>(), "color", plain.output, "color");
  show(plain);
  const PhByteArray expected = stored();
  LayerDrawing same;
  auto *unchanged = same.add<PhShaderHsvNode>();
  same.wire(same.add<PhShaderPictureNode>(), "color", unchanged, "color");
  same.wire(unchanged, "color", same.output, "color");
  show(same);
  EXPECT_LE(furthest(expected, stored(), false), 1);

  const auto changed = [&](float hue, float saturation, float value,
                           const char *output) {
    LayerDrawing drawing;
    auto *node = drawing.add<PhShaderHsvNode>();
    node->setColor(PhColor(0.8f, 0.4f, 0.4f, 1.0f));
    node->setHue(hue);
    node->setSaturation(saturation);
    node->setValue(value);
    if (std::string(output) == "color") {
      drawing.wire(node, output, drawing.output, "color");
    } else {
      auto *part = drawing.add<PhShaderMathNode>();
      part->setOperation(PhShaderMathNode::Operation::Divide);
      part->setB(std::string(output) == "hue" ? 360.0f : 1.0f);
      drawing.wire(node, output, part, "a");
      drawing.wire(part, "out", drawing.output, "color");
    }
    show(drawing);
    return center();
  };
  EXPECT_COLOR(changed(120.0f, 1.0f, 1.0f, "color"), 0.4f, 0.8f, 0.4f);
  EXPECT_COLOR(changed(-120.0f, 1.0f, 1.0f, "color"), 0.4f, 0.4f, 0.8f);
  EXPECT_COLOR(changed(60.0f, 2.0f, 0.5f, "color"), 0.4f, 0.4f, 0.0f);
  EXPECT_COLOR(changed(0.0f, 0.0f, 1.0f, "color"), 0.8f, 0.8f, 0.8f);
  EXPECT_NEAR(changed(90.0f, 1.0f, 1.0f, "hue").r, 0.25f, 0.01f);
  EXPECT_NEAR(changed(0.0f, 1.0f, 1.0f, "saturation").r, 0.5f, 0.01f);
  EXPECT_NEAR(changed(0.0f, 1.0f, 0.5f, "value").r, 0.4f, 0.01f);
}

// Worked out by the compiler, not the GPU: DXC's own is wrong below zero.
TEST_F(PhLayerShaderRender, TheFractionOfANegativeConstantCountsUp) {
  LayerDrawing drawing;
  auto *constant = drawing.add<PhShaderVector3Node>();
  constant->setValue({-0.2f, -1.7f, 1.4f});
  auto *fraction = drawing.add<PhShaderFunctionNode>();
  fraction->setFunction(PhShaderFunctionNode::Function::Fraction);
  drawing.wire(constant, "out", fraction, "in");
  drawing.wire(fraction, "out", drawing.output, "color");
  show(drawing);
  EXPECT_COLOR(center(), 0.8f, 0.3f, 0.4f);
}

TEST_F(PhLayerShaderRender, AMosaicIsOfSquares) {
  makeWide();
  LayerDrawing drawing;
  auto *mosaic = drawing.add<PhShaderMosaicNode>();
  mosaic->setCount(4.0f);
  drawing.wire(mosaic, "uv", drawing.output, "color");
  show(drawing);
  const PhImage image = picture();
  for (const auto &[x, y] : {std::pair{0, 0}, {7, 7}, {8, 7}, {63, 31}})
    EXPECT_COLOR(image.getPixel(x, y), (x / 8 + 0.5f) / 8, (y / 8 + 0.5f) / 4,
                 0.0f);
}

TEST_F(PhLayerShaderRender, ABlurKeepsColorsAndSoftensEdges) {
  addPicture();
  const auto blurred = [&](float radius) {
    LayerDrawing drawing;
    auto *blur = drawing.add<PhShaderBlurNode>();
    blur->setRadius(radius);
    drawing.wire(blur, "color", drawing.output, "color");
    drawing.wire(blur, "alpha", drawing.output, "opacity");
    show(drawing);
    EXPECT_TRUE(graph->program()->usesPicture);
  };
  drawn->setEnabled(false);
  const PhByteArray plain = stored();
  drawn->setEnabled(true);
  blurred(0.0f);
  EXPECT_LE(furthest(plain, stored(), false), 1) << "of no reach, no blur";

  // Red on the left; on the right nothing, whose green is not to be seen.
  auto image = std::make_shared<PhImage>(2, 1, PhPixelFormat::RGBA8);
  image->setPixel(0, 0, PhColor(0.8f, 0.0f, 0.0f, 1.0f));
  image->setPixel(1, 0, PhColor(0.0f, 1.0f, 0.0f, 0.0f));
  auto halves = std::make_shared<PhImageTextureResource>();
  halves->setMinFilter(PhTextureFilter::Nearest);
  halves->setMagFilter(PhTextureFilter::Nearest);
  halves->pushImage(std::move(image));
  halves->update();
  sprite->setTexture(PhRef<PhTextureResource>(halves));
  blurred(16.0f);
  const PhImage soft = picture();
  EXPECT_COLOR(soft.getPixel(2, 30), 0.8f, 0.0f, 0.0f);
  EXPECT_COLOR(soft.getPixel(61, 30), 0.0f, 0.0f, 0.0f);
  float before = 1.0f;
  for (const int x : {18, 25, 32, 39, 46}) {
    const PhColor here = soft.getPixel(x, 30);
    EXPECT_LT(here.r, before) << x;
    EXPECT_NEAR(here.g, 0.0f, 0.005f) << x;
    before = here.r;
  }
  EXPECT_NEAR(soft.getPixel(32, 30).r, 0.4f, 0.05f);
}

namespace {

// Picture -> Pass -> Sample -> Layer Output.
void drawThroughAPass(LayerDrawing &drawing) {
  auto *picture = drawing.add<PhShaderPictureNode>();
  auto *pass = drawing.add<PhShaderPassNode>();
  auto *read = drawing.add<PhShaderSampleNode>();
  drawing.wire(picture, "color", pass, "color");
  drawing.wire(picture, "alpha", pass, "alpha");
  drawing.wire(pass, "picture", read, "picture");
  drawing.wire(read, "color", drawing.output, "color");
  drawing.wire(read, "alpha", drawing.output, "opacity");
}

// `from` blurred, or the layer's own picture; what it is read with.
PhShaderSampleNode *
blurred(LayerDrawing &drawing, float radius, PhGraphNode *from = nullptr,
        PhShaderResolution resolution = PhShaderResolution::Full) {
  auto *blur = drawing.add<PhShaderGaussianBlurNode>();
  blur->setRadius(radius);
  blur->setResolution(resolution);
  if (from)
    drawing.wire(from, "picture", blur, "picture");
  auto *read = drawing.add<PhShaderSampleNode>();
  drawing.wire(blur, "picture", read, "picture");
  drawing.wire(read, "color", drawing.output, "color");
  drawing.wire(read, "alpha", drawing.output, "opacity");
  return read;
}

// How much is left at `distance` past the edge of a half that is full, of a
// blur that reaches `radius`: two standard deviations.
float edge(float distance, float radius) {
  return 0.5f * std::erfc(distance / (radius * 0.5f * std::sqrt(2.0f)));
}

// What a pass drew a frame earlier, to be made a part of what it draws.
PhShaderSampleNode *fedBack(LayerDrawing &drawing, PhShaderPassNode *pass) {
  auto *back = drawing.add<PhShaderFeedbackNode>();
  auto *read = drawing.add<PhShaderSampleNode>();
  drawing.wire(pass, "picture", back, "picture");
  drawing.wire(back, "picture", read, "picture");
  return read;
}

PhShaderMathNode *calculated(LayerDrawing &drawing,
                             PhShaderMathNode::Operation operation,
                             float b = 0.0f) {
  auto *node = drawing.add<PhShaderMathNode>();
  node->setOperation(operation);
  node->setB(b);
  return node;
}

// A pass that is `step` more in every frame, on the layer.
PhShaderPassNode *counting(LayerDrawing &drawing, float step) {
  auto *pass = drawing.add<PhShaderPassNode>();
  auto *more = calculated(drawing, PhShaderMathNode::Operation::Add, step);
  drawing.wire(fedBack(drawing, pass), "color", more, "a");
  drawing.wire(more, "out", pass, "color");
  auto *shown = drawing.add<PhShaderSampleNode>();
  drawing.wire(pass, "picture", shown, "picture");
  drawing.wire(shown, "color", drawing.output, "color");
  return pass;
}

std::shared_ptr<PhImageTextureResource> halves(const PhColor &left,
                                               const PhColor &right) {
  auto image = std::make_shared<PhImage>(2, 1, PhPixelFormat::RGBA8);
  image->setPixel(0, 0, left);
  image->setPixel(1, 0, right);
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setMinFilter(PhTextureFilter::Nearest);
  texture->setMagFilter(PhTextureFilter::Nearest);
  texture->pushImage(std::move(image));
  texture->update();
  return texture;
}

// A picture that is only there once the layer is about to be drawn, as a
// plate's is.
class LateSource : public PhLayerComponent, public PhTextureProvider2d {
public:
  std::shared_ptr<PhImageTextureResource> texture;
  bool ready = false;
  PhTextureResource *providedTexture() const override {
    return ready ? texture.get() : nullptr;
  }
  void renderOffscreen2d(PhGpuCommandBuffer &) override { ready = true; }
};

} // namespace

// A picture drawn by the way of a pass is the picture: whatever part of it the
// layer shows, whichever way round, see-through where it is, on either canvas.
TEST_F(PhLayerShaderRender, APassKeepsThePictureAsItIs) {
  addPicture();
  LayerDrawing straight, passed;
  auto *picture = straight.add<PhShaderPictureNode>();
  straight.wire(picture, "color", straight.output, "color");
  straight.wire(picture, "alpha", straight.output, "opacity");
  drawThroughAPass(passed);
  auto other = std::make_shared<PhLayerShaderResource>();
  other->setModel(passed.model());
  ASSERT_TRUE(other->waitBuilt(30s));
  ASSERT_TRUE(other->program()) << other->status().message;
  ASSERT_EQ(other->program()->passes.size(), 1u);
  show(straight);
  for (const auto mode : {PhSceneColorMode::Sdr, PhSceneColorMode::Hdr}) {
    scene.setColorMode(mode);
    for (const bool altered : {false, true}) {
      renderer->setTint(altered ? PhColor(0.5f, 0.75f, 1.0f, 0.8f)
                                : PhColor(1.0f, 1.0f, 1.0f, 1.0f));
      layer->setOpacity(altered ? 0.5f : 1.0f);
      sprite->setFlipHorizontal(altered);
      sprite->setCropLeft(altered ? 0.25f : 0.0f);
      drawn->setGraph(PhRef<PhLayerShaderResource>(graph));
      const PhByteArray expected = stored();
      drawn->setGraph(PhRef<PhLayerShaderResource>(other));
      const bool half = mode == PhSceneColorMode::Hdr;
      const int most = furthest(expected, stored(), half);
      EXPECT_GE(most, 0);
      EXPECT_LE(most, half ? 8 : 1) << "altered " << altered;
    }
  }
}

// One picture of a sheet, enlarged with a filter that mixes neighbours: up to
// its very edges there is nothing of the ones around it, whichever way it is
// read and whichever way round it is.
TEST_F(PhLayerShaderRender, OnePictureOfASheetShowsNothingOfTheNext) {
  addPicture();
  // Three by three of 2x2 texels, green in the middle of red.
  auto image = std::make_shared<PhImage>(6, 6, PhPixelFormat::RGBA8);
  for (int y = 0; y < 6; ++y)
    for (int x = 0; x < 6; ++x) {
      const bool middle = x / 2 == 1 && y / 2 == 1;
      image->setPixel(
          x, y,
          PhColor(middle ? 0.0f : 1.0f, middle ? 0.8f : 0.0f, 0.0f, 1.0f));
    }
  auto sheet = std::make_shared<PhImageTextureResource>();
  sheet->setMinFilter(PhTextureFilter::Linear);
  sheet->setMagFilter(PhTextureFilter::Linear);
  sheet->pushImage(std::move(image));
  sheet->update();
  sprite->setTexture(PhRef<PhTextureResource>(sheet));
  sprite->setColumns(3);
  sprite->setRows(3);
  sprite->setFrame(4);

  LayerDrawing straight, there, passed;
  straight.wire(straight.add<PhShaderPictureNode>(), "color", straight.output,
                "color");
  auto *read = there.add<PhShaderPictureNode>();
  there.wire(there.add<PhShaderUvNode>(), "uv", read, "uv");
  there.wire(read, "color", there.output, "color");
  drawThroughAPass(passed);
  const std::pair<const char *, const LayerDrawing *> ways[] = {
      {"straight", &straight}, {"by its uv", &there}, {"by a pass", &passed}};
  for (const auto &[way, drawing] : ways) {
    show(*drawing);
    for (const bool flipped : {false, true}) {
      sprite->setFlipHorizontal(flipped);
      sprite->setFlipVertical(flipped);
      const PhImage shown = picture();
      for (const int x : {0, kSize / 2, kSize - 1})
        for (const int y : {0, kSize / 2, kSize - 1}) {
          SCOPED_TRACE(std::format("{} {} at {}, {}", way,
                                   flipped ? "flipped" : "upright", x, y));
          EXPECT_COLOR(shown.getPixel(x, y), 0.0f, 0.8f, 0.0f);
        }
    }
  }
}

// A picture of light is toned down on an SDR canvas, a pass between or not.
TEST_F(PhLayerShaderRender, APassTakesLightAsTheLayerDoes) {
  addPicture();
  auto image = std::make_shared<PhImage>(1, 1, PhPixelFormat::RGBA16F);
  const uint16_t light[4] = {0x4400, 0x3800, 0x2a66, 0x3c00}; // 4, .5, .05, 1
  std::memcpy(image->data(), light, sizeof(light));
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->pushImage(std::move(image));
  texture->update();
  ASSERT_TRUE(phHoldsLinearLight(texture->gpuTexture()->format()));
  sprite->setTexture(PhRef<PhTextureResource>(texture));
  LayerDrawing straight, passed;
  straight.wire(straight.add<PhShaderPictureNode>(), "color", straight.output,
                "color");
  drawThroughAPass(passed);
  for (const auto mode : {PhSceneColorMode::Sdr, PhSceneColorMode::Hdr}) {
    scene.setColorMode(mode);
    show(straight);
    const PhByteArray expected = stored();
    show(passed);
    const bool half = mode == PhSceneColorMode::Hdr;
    EXPECT_LE(furthest(expected, stored(), half), half ? 8 : 1);
  }
}

// Nor has it bands there: an SDR canvas has 8 bits, and light has steps
// between.
TEST_F(PhLayerShaderRender, ASlowFalloffOfLightHasNoBands) {
  addPicture();
  const auto signalAt = [](int x) {
    return 0.101f + 0.004f * static_cast<float>(x) / kSize;
  };
  auto image = std::make_shared<PhImage>(kSize, kSize, PhPixelFormat::RGBA16F);
  auto *halves = reinterpret_cast<Eigen::half *>(image->data());
  for (int i = 0; i < kSize * kSize; ++i) {
    std::fill_n(halves + size_t(i) * 4, 3,
                static_cast<Eigen::half>(std::pow(signalAt(i % kSize), 2.2f)));
    halves[size_t(i) * 4 + 3] = Eigen::half(1.0f);
  }
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->pushImage(std::move(image));
  texture->update();
  sprite->setTexture(PhRef<PhTextureResource>(texture));
  LayerDrawing straight, passed;
  straight.wire(straight.add<PhShaderPictureNode>(), "color", straight.output,
                "color");
  drawThroughAPass(passed);
  for (const LayerDrawing *drawing : {&straight, &passed}) {
    SCOPED_TRACE(drawing == &straight ? "straight" : "by a pass");
    show(*drawing);
    const PhByteArray shown = stored();
    ASSERT_EQ(shown.size(), size_t{4} * kSize * kSize);
    constexpr int kBlock = 16;
    for (int left = 0; left < kSize; left += kBlock) {
      double off = 0.0;
      for (int i = 0; i < kBlock * kBlock; ++i) {
        const int x = left + i % kBlock, y = 16 + i / kBlock;
        off += shown.data()[(size_t{kSize} * y + x) * 4] - 255.0 * signalAt(x);
      }
      EXPECT_NEAR(off / (kBlock * kBlock), 0.0, 0.1) << left;
    }
  }
}

// Its curve is a Gaussian's, however far it reaches, at any resolution.
TEST_F(PhLayerShaderRender, AGaussianBlurIsOne) {
  addPicture();
  // What is see-through on the right has a green that is not to be seen.
  sprite->setTexture(PhRef<PhTextureResource>(halves(
      PhColor(0.8f, 0.0f, 0.0f, 1.0f), PhColor(0.0f, 1.0f, 0.0f, 0.0f))));
  for (const auto resolution :
       {PhShaderResolution::Full, PhShaderResolution::Half,
        PhShaderResolution::Quarter})
    for (const float radius : {6.0f, 10.0f, 16.0f, 24.0f, 32.0f}) {
      if (resolution == PhShaderResolution::Quarter && radius < 16.0f)
        continue; // finer than its pixels
      LayerDrawing drawing;
      blurred(drawing, radius, nullptr, resolution);
      show(drawing);
      const PhImage soft = picture();
      float furthest = 0.0f;
      for (int x = 0; x < kSize; ++x) {
        const PhColor here = soft.getPixel(x, 30);
        furthest = std::max(
            furthest,
            std::abs(here.r - 0.8f * edge(x + 0.5f - kSize / 2.0f, radius)));
        EXPECT_NEAR(here.g, 0.0f, 0.005f) << x;
      }
      printf("resolution 1/%d radius %.0f: off by at most %.4f\n",
             static_cast<int>(resolution), radius, furthest);
      EXPECT_LT(furthest, 0.02f)
          << radius << " at 1/" << static_cast<int>(resolution);
    }
}

// Nothing in the picture is weighed more for where it is, which would show as
// stripes: a line is as bright wherever it is.
TEST_F(PhLayerShaderRender, AGaussianBlurHasNoStripes) {
  addPicture();
  for (const float radius : {11.0f, 13.0f, 15.0f, 21.0f, 23.0f}) {
    LayerDrawing drawing;
    blurred(drawing, radius);
    show(drawing);
    float least = 1.0f, most = 0.0f;
    for (int at = kSize / 2 - 8; at < kSize / 2 + 8; ++at) {
      auto image = std::make_shared<PhImage>(kSize, 1, PhPixelFormat::RGBA8);
      for (int x = 0; x < kSize; ++x)
        image->setPixel(x, 0,
                        x >= at && x < at + 4
                            ? PhColor(1.0f, 1.0f, 1.0f, 1.0f)
                            : PhColor(0.0f, 0.0f, 0.0f, 1.0f));
      auto texture = std::make_shared<PhImageTextureResource>();
      texture->pushImage(std::move(image));
      texture->update();
      sprite->setTexture(PhRef<PhTextureResource>(texture));
      const float here = picture().getPixel(at + 2, 30).r;
      least = std::min(least, here);
      most = std::max(most, here);
    }
    printf("radius %.0f: a line is %.4f to %.4f\n", radius, least, most);
    EXPECT_LT(most - least, 0.1f * most) << radius;
  }
}

TEST_F(PhLayerShaderRender, AGaussianBlurOfNoReachIsThePicture) {
  addPicture();
  LayerDrawing drawing;
  blurred(drawing, 0.0f);
  show(drawing);
  const PhByteArray with = stored();
  drawn->setEnabled(false);
  EXPECT_LE(furthest(stored(), with, false), 1);
}

// Up and down as it does across, on a layer that is no square; past the
// picture's edge the edge goes on.
TEST_F(PhLayerShaderRender, AGaussianBlurIsRoundOnAWideLayer) {
  makeWide();
  addPicture();
  LayerDrawing drawing;
  // A dot of 8 by 8 pixels in the middle.
  auto image =
      std::make_shared<PhImage>(kSize, kSize / 2, PhPixelFormat::RGBA8);
  for (int y = 0; y < kSize / 2; ++y)
    for (int x = 0; x < kSize; ++x)
      image->setPixel(x, y,
                      x >= 28 && x < 36 && y >= 12 && y < 20
                          ? PhColor(1.0f, 1.0f, 1.0f, 1.0f)
                          : PhColor(0.0f, 0.0f, 0.0f, 1.0f));
  auto dot = std::make_shared<PhImageTextureResource>();
  dot->pushImage(std::move(image));
  dot->update();
  sprite->setTexture(PhRef<PhTextureResource>(dot));
  blurred(drawing, 12.0f);
  show(drawing);
  const PhImage soft = picture();
  for (const int away : {2, 5, 8, 11}) {
    const float right = soft.getPixel(32 + away, 16).r;
    EXPECT_NEAR(soft.getPixel(31 - away, 16).r, right, 0.012f) << away;
    EXPECT_NEAR(soft.getPixel(32, 16 + away).r, right, 0.012f) << away;
    EXPECT_NEAR(soft.getPixel(32, 15 - away).r, right, 0.012f) << away;
  }
  // What a Gaussian leaves in the middle of a square 8 wide.
  const float across = 1.0f - 2.0f * edge(4.0f, 12.0f);
  EXPECT_NEAR(soft.getPixel(32, 16).r, across * across, 0.012f);

  sprite->setTexture(
      PhRef<PhTextureResource>(flatTexture(PhColor(0.6f, 0.3f, 0.9f, 1.0f))));
  const PhImage flat = picture();
  for (const auto &[x, y] : {std::pair{0, 0}, {63, 0}, {0, 31}, {63, 31}})
    EXPECT_COLOR(flat.getPixel(x, y), 0.6f, 0.3f, 0.9f);
}

// A radius that a layer sets, and a timeline moves, compiles nothing.
TEST_F(PhLayerShaderRender, ALayerSetsHowFarABlurReaches) {
  addPicture();
  sprite->setTexture(PhRef<PhTextureResource>(halves(
      PhColor(1.0f, 1.0f, 1.0f, 1.0f), PhColor(0.0f, 0.0f, 0.0f, 1.0f))));
  LayerDrawing drawing;
  auto *reach = drawing.add<PhShaderFloatNode>();
  reach->setParameter("reach");
  reach->setValue(8.0f);
  auto *blur = drawing.add<PhShaderGaussianBlurNode>();
  drawing.wire(reach, "out", blur, "radius");
  auto *read = drawing.add<PhShaderSampleNode>();
  drawing.wire(blur, "picture", read, "picture");
  drawing.wire(read, "color", drawing.output, "color");
  show(drawing);
  const auto program = graph->program();
  EXPECT_NEAR(picture().getPixel(39, 30).r, edge(7.5f, 8.0f), 0.02f);
  drawn->setValue("reach", PhVariant(24.0));
  EXPECT_NEAR(picture().getPixel(39, 30).r, edge(7.5f, 24.0f), 0.02f);
  EXPECT_EQ(graph->program(), program);
}

// One blur of another's picture, and what a pass drew read elsewhere.
TEST_F(PhLayerShaderRender, PicturesGoFromNodeToNode) {
  addPicture();
  sprite->setTexture(PhRef<PhTextureResource>(halves(
      PhColor(1.0f, 1.0f, 1.0f, 1.0f), PhColor(0.0f, 0.0f, 0.0f, 1.0f))));
  LayerDrawing twice;
  auto *first = twice.add<PhShaderGaussianBlurNode>();
  first->setRadius(12.0f);
  blurred(twice, 16.0f, first);
  show(twice);
  EXPECT_EQ(graph->program()->passes.size(), 5u);
  const PhImage soft = picture();
  // Two Gaussians are one, their squares added.
  for (const int x : {20, 28, 36, 44})
    EXPECT_NEAR(soft.getPixel(x, 30).r, edge(x + 0.5f - 32.0f, 20.0f), 0.02f)
        << x;

  LayerDrawing mirrored;
  auto *uv = mirrored.add<PhShaderUvNode>();
  uv->setTiling({-1.0f, 1.0f});
  uv->setOffset({1.0f, 0.0f});
  auto *pass = mirrored.add<PhShaderPassNode>();
  auto *read = mirrored.add<PhShaderSampleNode>();
  mirrored.wire(mirrored.add<PhShaderPictureNode>(), "color", pass, "color");
  mirrored.wire(pass, "picture", read, "picture");
  mirrored.wire(uv, "uv", read, "uv");
  mirrored.wire(read, "color", mirrored.output, "color");
  show(mirrored);
  const PhImage other = picture();
  EXPECT_COLOR(other.getPixel(5, 30), 0.0f, 0.0f, 0.0f);
  EXPECT_COLOR(other.getPixel(58, 30), 1.0f, 1.0f, 1.0f);
}

// Numbers no colour has come through as they are.
TEST_F(PhLayerShaderRender, APassOfDataKeepsItsNumbers) {
  for (const auto content :
       {PhShaderPassNode::Content::Data, PhShaderPassNode::Content::Color}) {
    LayerDrawing drawing;
    auto *number = drawing.add<PhShaderVector3Node>();
    number->setValue({-3.0f, 1000.25f, 0.5f});
    auto *pass = drawing.add<PhShaderPassNode>();
    pass->setContent(content);
    pass->setAlpha(0.25f);
    drawing.wire(number, "out", pass, "color");
    auto *read = drawing.add<PhShaderSampleNode>();
    drawing.wire(pass, "picture", read, "picture");
    // -3 + 4 = 1, 1000.25 - 1000 = 0.25, 0.5.
    auto *more = drawing.add<PhShaderVector3Node>();
    more->setValue({4.0f, -1000.0f, 0.0f});
    auto *sum = drawing.add<PhShaderMathNode>();
    sum->setOperation(PhShaderMathNode::Operation::Add);
    drawing.wire(read, "color", sum, "a");
    drawing.wire(more, "out", sum, "b");
    drawing.wire(sum, "out", drawing.output, "color");
    show(drawing);
    EXPECT_EQ(graph->program()->passes[0].data,
              content == PhShaderPassNode::Content::Data);
    if (content == PhShaderPassNode::Content::Data)
      EXPECT_COLOR(center(), 1.0f, 0.25f, 0.5f);
  }
}

// A long chain takes the textures that are read at once, not one a pass; the
// same ones the next time, and others for another size.
TEST_F(PhLayerShaderRender, PassesShareTheirTextures) {
  LayerDrawing drawing;
  PhGraphNode *before = drawing.add<PhShaderPassNode>();
  for (int i = 0; i < 6; ++i) {
    auto *blur = drawing.add<PhShaderGaussianBlurNode>();
    drawing.wire(before, "picture", blur, "picture");
    before = blur;
  }
  auto *read = drawing.add<PhShaderSampleNode>();
  drawing.wire(before, "picture", read, "picture");
  drawing.wire(read, "color", drawing.output, "color");
  show(drawing);
  ASSERT_EQ(graph->program()->passes.size(), 13u);

  PhGraphMaterial2d material(graph->program());
  material.size = {64.0f, 32.0f};
  PhGraphPasses passes;
  EXPECT_FALSE(passes.texture(12));
  auto *device = PhEngine::instance().getSubsystem<PhGpuServer>().device();
  const auto render = [&] {
    auto cb = device->acquireCommandBuffer();
    ASSERT_TRUE(passes.render(*cb, material, {}, /*nextFrame=*/true));
    cb->submit(/*waitForIdle=*/true);
  };
  render();
  EXPECT_LE(passes.textureCount(), 4u);
  ASSERT_TRUE(passes.texture(12));
  EXPECT_EQ(passes.texture(12)->width(), 64u);
  EXPECT_EQ(passes.texture(12)->height(), 32u);
  const auto *same = passes.texture(12);
  render();
  EXPECT_EQ(passes.texture(12), same);
  material.size = {100000.0f, 100.0f};
  render();
  EXPECT_EQ(passes.texture(12)->width(), 16384u);
  EXPECT_EQ(passes.texture(12)->height(), 16u);
}

// What was compiled is all there is to draw with where the compiler is not.
TEST_F(PhLayerShaderRender, PassesAreKeptWithTheShader) {
  addPicture();
  LayerDrawing drawing;
  blurred(drawing, 12.0f);
  show(drawing);
  const PhByteArray expected = stored();
  const std::string file =
      PhFilePath::toUtf8(project.path / "Blur.layershader");
  ASSERT_TRUE(graph->saveSource(file));

  auto &providers = PhEngine::instance().getSubsystem<PhProviderServer>();
  providers.remove("shaderGraph", "shadercross");
  auto again = std::make_shared<PhLayerShaderResource>();
  again->loadSource(file);
  again->setId(graph->id());
  again->load();
  EXPECT_TRUE(again->waitBuilt(30s));
  providers.add<PhShaderGraphCompiler>(
      std::make_shared<PhShaderCross>(bundle()));
  ASSERT_TRUE(again->program()) << again->status().message;
  EXPECT_EQ(again->status().severity, PhSeverity::Ok);
  ASSERT_EQ(again->program()->passes.size(), 3u);
  EXPECT_TRUE(again->program()->passes[0].mipmaps);
  drawn->setGraph(PhRef<PhLayerShaderResource>(again));
  EXPECT_EQ(furthest(expected, stored(), false), 0);
}

TEST_F(PhLayerShaderRender, AFeedbackGoesOnFromFrameToFrame) {
  LayerDrawing drawing;
  counting(drawing, 0.1f);
  show(drawing);
  double now = 0.0;
  const auto next = [&] {
    scene.advanceContent(now += 1.0 / 60.0);
    return center();
  };
  EXPECT_TRUE(drawn->hasLiveContent());
  EXPECT_COLOR(next(), 0.1f, 0.1f, 0.1f);
  EXPECT_COLOR(next(), 0.2f, 0.2f, 0.2f);
  EXPECT_COLOR(next(), 0.3f, 0.3f, 0.3f);
  // A capture draws the moment once more, and is no frame.
  EXPECT_COLOR(center(), 0.3f, 0.3f, 0.3f);
  EXPECT_COLOR(center(), 0.3f, 0.3f, 0.3f);
  EXPECT_COLOR(next(), 0.4f, 0.4f, 0.4f);

  // A number changed in the graph does not end what there is.
  LayerDrawing faster;
  counting(faster, 0.2f);
  show(faster);
  EXPECT_COLOR(next(), 0.6f, 0.6f, 0.6f);

  drawn->reset();
  EXPECT_COLOR(next(), 0.2f, 0.2f, 0.2f);
  EXPECT_COLOR(next(), 0.4f, 0.4f, 0.4f);
  // Shown anew by a switcher, or of another size.
  layer->rewind();
  EXPECT_COLOR(next(), 0.2f, 0.2f, 0.2f);
  EXPECT_COLOR(next(), 0.4f, 0.4f, 0.4f);
  layer->setSize({kSize / 1.0f, kSize - 2.0f});
  EXPECT_COLOR(next(), 0.2f, 0.2f, 0.2f);
  EXPECT_COLOR(next(), 0.4f, 0.4f, 0.4f);
  scene.start();
  EXPECT_COLOR(next(), 0.2f, 0.2f, 0.2f);
  EXPECT_COLOR(next(), 0.4f, 0.4f, 0.4f);
  scene.stop();
  EXPECT_COLOR(next(), 0.2f, 0.2f, 0.2f);
}

// Each texel from its own place, however often: nothing creeps, nor blurs.
TEST_F(PhLayerShaderRender, AFeedbackStaysWhereItIs) {
  addPicture();
  LayerDrawing drawing;
  auto *back = drawing.add<PhShaderFeedbackNode>();
  auto *read = drawing.add<PhShaderSampleNode>();
  auto *pass = drawing.add<PhShaderPassNode>();
  drawing.wire(pass, "picture", back, "picture");
  drawing.wire(back, "picture", read, "picture");
  // The layer's picture in the first frame, then what there is already.
  auto *first = drawing.add<PhShaderPictureNode>();
  for (const char *part : {"color", "alpha"}) {
    auto *seen = drawing.add<PhShaderFloatNode>();
    seen->setParameter("take");
    auto *mix = drawing.add<PhShaderMixNode>();
    drawing.wire(read, part, mix, "a");
    drawing.wire(first, part, mix, "b");
    drawing.wire(seen, "out", mix, "amount");
    drawing.wire(mix, "out", pass, part);
  }
  auto *shown = drawing.add<PhShaderSampleNode>();
  drawing.wire(pass, "picture", shown, "picture");
  drawing.wire(shown, "color", drawing.output, "color");
  drawing.wire(shown, "alpha", drawing.output, "opacity");
  show(drawing);
  drawn->setValue("take", PhVariant(1.0));
  scene.advanceContent(1.0);
  const PhByteArray expected = stored();
  drawn->setValue("take", PhVariant(0.0));
  for (int i = 0; i < 50; ++i) {
    scene.advanceContent(2.0 + i);
    stored();
  }
  EXPECT_LE(furthest(expected, stored(), false), 1);
}

TEST_F(PhLayerShaderRender, ATrailFadesAlikeAtAnyFrameRate) {
  LayerDrawing drawing;
  auto *pass = drawing.add<PhShaderPassNode>();
  auto *time = drawing.add<PhShaderFrameTimeNode>();
  time->setHalfLife(0.25f);
  auto *fade = calculated(drawing, PhShaderMathNode::Operation::Multiply);
  drawing.wire(fedBack(drawing, pass), "color", fade, "a");
  drawing.wire(time, "keep", fade, "b");
  auto *light = drawing.add<PhShaderFloatNode>();
  light->setParameter("light");
  auto *more = calculated(drawing, PhShaderMathNode::Operation::Max);
  drawing.wire(fade, "out", more, "a");
  drawing.wire(light, "out", more, "b");
  drawing.wire(more, "out", pass, "color");
  auto *shown = drawing.add<PhShaderSampleNode>();
  drawing.wire(pass, "picture", shown, "picture");
  drawing.wire(shown, "color", drawing.output, "color");
  // 16 bits round a little away in each frame.
  for (const auto [content, off] :
       {std::pair(PhShaderPassNode::Content::Data, 0.004f),
        std::pair(PhShaderPassNode::Content::Color, 0.015f)}) {
    pass->setContent(content);
    show(drawing);
    for (const int rate : {24, 60, 240}) {
      drawn->reset();
      drawn->setValue("light", PhVariant(1.0));
      scene.advanceContent(10.0);
      EXPECT_COLOR(center(), 1.0f, 1.0f, 1.0f);
      drawn->setValue("light", PhVariant(0.0));
      for (int i = 1; i <= rate / 2; ++i) {
        scene.advanceContent(10.0 + static_cast<double>(i) / rate);
        stored();
      }
      const float left = center().r;
      printf("%d a second: %.4f\n", rate, left);
      EXPECT_NEAR(left, 0.25f, off) << rate;
    }
  }
}

// In the layer's own shader too, with no pass at all; and never a leap.
TEST_F(PhLayerShaderRender, KnowsHowLongAFrameTook) {
  LayerDrawing drawing;
  auto *time = drawing.add<PhShaderFrameTimeNode>();
  auto *tenfold =
      calculated(drawing, PhShaderMathNode::Operation::Multiply, 10.0f);
  drawing.wire(time, "seconds", tenfold, "a");
  drawing.wire(tenfold, "out", drawing.output, "color");
  show(drawing);
  const auto at = [&](double moment) {
    scene.advanceContent(moment);
    return center();
  };
  EXPECT_COLOR(at(5.0), 0.0f, 0.0f, 0.0f);
  EXPECT_COLOR(at(5.05), 0.5f, 0.5f, 0.5f);
  EXPECT_COLOR(center(), 0.5f, 0.5f, 0.5f);
  EXPECT_COLOR(at(5.07), 0.2f, 0.2f, 0.2f);
  EXPECT_COLOR(at(60.0), 1.0f, 1.0f, 1.0f);
}

// What is no number would be there for good, and grow.
TEST_F(PhLayerShaderRender, AFeedbackGetsOverWhatIsNoNumber) {
  for (const auto content :
       {PhShaderPassNode::Content::Data, PhShaderPassNode::Content::Color}) {
    using Operation = PhShaderMathNode::Operation;
    LayerDrawing drawing;
    auto *pass = counting(drawing, 0.1f);
    pass->setContent(content);
    // 0 / 0 while `size` is 0, and 0 otherwise.
    auto *zero = drawing.add<PhShaderFloatNode>();
    zero->setParameter("zero");
    auto *size = drawing.add<PhShaderFloatNode>();
    size->setParameter("size");
    auto *none = calculated(drawing, Operation::Divide);
    drawing.wire(zero, "out", none, "a");
    drawing.wire(size, "out", none, "b");
    auto *sum = calculated(drawing, Operation::Add);
    drawing.wire(fedBack(drawing, pass), "color", sum, "a");
    drawing.wire(none, "out", sum, "b");
    auto *more = calculated(drawing, Operation::Add, 0.1f);
    drawing.wire(sum, "out", more, "a");
    drawing.wire(more, "out", pass, "color");
    show(drawing);
    drawn->reset();
    double now = 0.0;
    const auto next = [&](double value) {
      drawn->setValue("size", PhVariant(value));
      scene.advanceContent(++now);
      return center();
    };
    next(1.0);
    EXPECT_COLOR(next(1.0), 0.2f, 0.2f, 0.2f);
    next(0.0);
    EXPECT_COLOR(next(1.0), 0.1f, 0.1f, 0.1f);
  }
}

// A project without the compiler: what is kept, and read of it, is on record.
TEST_F(PhLayerShaderRender, FeedbacksAreKeptWithTheShader) {
  LayerDrawing drawing;
  counting(drawing, 0.25f);
  show(drawing);
  const std::string file =
      PhFilePath::toUtf8(project.path / "Count.layershader");
  ASSERT_TRUE(graph->saveSource(file));
  auto &providers = PhEngine::instance().getSubsystem<PhProviderServer>();
  providers.remove("shaderGraph", "shadercross");
  auto again = std::make_shared<PhLayerShaderResource>();
  again->loadSource(file);
  again->setId(graph->id());
  again->load();
  EXPECT_TRUE(again->waitBuilt(30s));
  providers.add<PhShaderGraphCompiler>(
      std::make_shared<PhShaderCross>(bundle()));
  ASSERT_TRUE(again->program()) << again->status().message;
  EXPECT_EQ(again->status().severity, PhSeverity::Ok);
  drawn->setGraph(PhRef<PhLayerShaderResource>(again));
  for (const float level : {0.25f, 0.5f, 0.75f}) {
    scene.advanceContent(level);
    EXPECT_COLOR(center(), level, level, level);
  }
}

// Two for what is kept, that no other pass draws into.
TEST_F(PhLayerShaderRender, AFeedbackTakesTwoTextures) {
  LayerDrawing drawing;
  counting(drawing, 0.1f);
  show(drawing);
  PhGraphMaterial2d material(graph->program());
  material.size = {64.0f, 32.0f};
  PhGraphPasses passes;
  auto *device = PhEngine::instance().getSubsystem<PhGpuServer>().device();
  const auto render = [&](bool nextFrame) {
    auto cb = device->acquireCommandBuffer();
    ASSERT_TRUE(passes.render(*cb, material, {}, nextFrame));
    cb->submit(/*waitForIdle=*/true);
  };
  render(true);
  const auto *first = passes.texture(0);
  const auto *nothing = passes.previous(0);
  EXPECT_EQ(passes.textureCount(), 2u);
  EXPECT_NE(nothing, nullptr);
  render(true);
  EXPECT_EQ(passes.previous(0), first);
  const auto *second = passes.texture(0);
  EXPECT_NE(second, first);
  render(false);
  EXPECT_EQ(passes.previous(0), first);
  EXPECT_EQ(passes.texture(0), second);
  render(true);
  EXPECT_EQ(passes.previous(0), second);
  EXPECT_EQ(passes.texture(0), first);
  passes.forget();
  EXPECT_EQ(passes.texture(0), nullptr);
  render(true);
  EXPECT_EQ(passes.previous(0), nothing);
}

// ── Code written by hand ─────────────────────────────────────────────────────

PhShaderCodeNode *coded(LayerDrawing &drawing, const std::string &code) {
  auto *node = drawing.add<PhShaderCodeNode>();
  node->setCode(code);
  return node;
}

TEST_F(PhLayerShaderRender, CodeIsGivenWhatItsArgumentsSay) {
  LayerDrawing drawing;
  auto *code = coded(drawing, R"(
static const float kHalf = 0.5;
float half_of(float x) { return x * kHalf; }
void main(float2 uv, float3 tint, float amount = half_of(0.5), int count,
          bool on, float3 vector = float3(0.0, 0.0, 1.0), float none,
          out float3 color, out float right)
{
    color = float3(tint.r * amount, on ? count / 10.0 : 0.0, vector.z - none);
    right = uv.x;
})");
  auto *tint = drawing.add<PhShaderColorNode>();
  tint->setValue(PhColor(0.8f, 0.0f, 0.0f, 1.0f));
  drawing.wire(tint, "color", code, "tint");
  // 2.7 is 3, and what is over a half is true.
  auto *count = drawing.add<PhShaderFloatNode>();
  count->setValue(2.7f);
  drawing.wire(count, "out", code, "count");
  drawing.wire(count, "out", code, "on");
  drawing.wire(code, "color", drawing.output, "color");
  show(drawing);
  EXPECT_COLOR(center(), 0.2f, 0.3f, 1.0f);
  drawing.wire(code, "right", drawing.output, "opacity");
  show(drawing);
  const PhImage across = picture();
  EXPECT_NEAR(across.getPixel(16, 5).b, 16.5f / kSize, 0.01f);
  EXPECT_NEAR(across.getPixel(48, 50).b, 48.5f / kSize, 0.01f);
}

// What it reads is what the nodes read: the layer's picture, whatever part of
// it is shown and in whichever way, a pass and its numbers.
TEST_F(PhLayerShaderRender, CodeReadsPicturesAsTheNodesDo) {
  addPicture();
  sprite->setCropLeft(0.25f);
  sprite->setFlipHorizontal(true);
  const char *kSample = "float4 main(float2 uv, Picture source)\n"
                        "{ return source.Sample(uv * 0.5 + 0.25); }";
  // The same by one pixel after the other: where it lies is worked out here.
  for (const bool pass : {false, true})
    for (const auto mode : {PhSceneColorMode::Sdr, PhSceneColorMode::Hdr}) {
      scene.setColorMode(mode);
      LayerDrawing nodes, code;
      for (LayerDrawing *drawing : {&nodes, &code}) {
        PhShaderPassNode *drawn = nullptr;
        if (pass) {
          auto *picture = drawing->add<PhShaderPictureNode>();
          drawn = drawing->add<PhShaderPassNode>();
          drawing->wire(picture, "color", drawn, "color");
          drawing->wire(picture, "alpha", drawn, "alpha");
        }
        PhGraphNode *read = nullptr;
        const char *color = "color";
        if (drawing == &code) {
          read = coded(*drawing, kSample);
          if (drawn)
            drawing->wire(drawn, "picture", read, "source");
          color = "out";
        } else {
          read = drawing->add<PhShaderSampleNode>();
          if (drawn)
            drawing->wire(drawn, "picture", read, "picture");
          auto *uv = drawing->add<PhShaderUvNode>();
          uv->setTiling({0.5f, 0.5f});
          uv->setOffset({0.25f, 0.25f});
          drawing->wire(uv, "uv", read, "uv");
        }
        drawing->wire(read, color, drawing->output, "color");
        drawing->wire(read, "alpha", drawing->output, "opacity");
      }
      show(nodes);
      const PhByteArray expected = stored();
      show(code);
      EXPECT_EQ(furthest(expected, stored(), mode == PhSceneColorMode::Hdr), 0)
          << "pass " << pass;
    }
}

// Conway's life: a glider is one square on, down and right, after four steps.
// Whole pixels, numbers from frame to frame, a loop, and its own first frame.
TEST_F(PhLayerShaderRender, CodePlaysLife) {
  LayerDrawing drawing;
  auto *life = coded(drawing, R"(
bool alive(Picture world, int2 at) { return world.Load(at).r > 0.5; }
bool first(int2 at)
{
    static const int2 glider[5] = {int2(1, 0), int2(2, 1), int2(0, 2),
                                   int2(1, 2), int2(2, 2)};
    for (int i = 0; i < 5; ++i)
        if (all(at == glider[i] + 10)) return true;
    return false;
}
float4 main(float2 uv, Picture world)
{
    int2 at = (int2)floor(uv * SIZE);
    // Nothing has been drawn yet.
    if (world.Load(int2(0, 0)).a < 0.5)
        return float4(first(at) ? 1.0 : 0.0, 0.0, 0.0, 1.0);
    int near = 0;
    for (int y = -1; y <= 1; ++y)
        for (int x = -1; x <= 1; ++x)
            if ((x != 0 || y != 0) && alive(world, at + int2(x, y))) ++near;
    bool on = near == 3 || (near == 2 && alive(world, at));
    return float4(on ? 1.0 : 0.0, world.Size().x / 100.0, 0.0, 1.0);
}
)");
  life->setCode("#define SIZE 64\n" + life->code());
  auto *pass = drawing.add<PhShaderPassNode>();
  pass->setContent(PhShaderPassNode::Content::Data);
  auto *back = drawing.add<PhShaderFeedbackNode>();
  drawing.wire(pass, "picture", back, "picture");
  drawing.wire(back, "picture", life, "world");
  drawing.wire(life, "out", pass, "color");
  drawing.wire(life, "alpha", pass, "alpha");
  auto *shown = drawing.add<PhShaderSampleNode>();
  drawing.wire(pass, "picture", shown, "picture");
  drawing.wire(shown, "color", drawing.output, "color");
  show(drawing);
  const auto squares = [&] {
    std::vector<std::pair<int, int>> on;
    const PhImage world = picture();
    for (int y = 0; y < kSize; ++y)
      for (int x = 0; x < kSize; ++x)
        if (world.getPixel(x, y).r > 0.5f)
          on.emplace_back(x, y);
    return on;
  };
  scene.advanceContent(0.0);
  auto expected = squares();
  ASSERT_EQ(expected.size(), 5u);
  for (int step = 1; step <= 40; ++step) {
    scene.advanceContent(step);
    stored();
  }
  for (auto &[x, y] : expected) {
    x += 10;
    y += 10;
  }
  EXPECT_EQ(squares(), expected);
  EXPECT_NEAR(center().g, 0.64f, 0.01f);
}

// Only code that asks for smaller levels has them made.
TEST_F(PhLayerShaderRender, CodeReadsSmallerLevels) {
  addPicture();
  sprite->setTexture(PhRef<PhTextureResource>(halves(
      PhColor(1.0f, 0.0f, 0.0f, 1.0f), PhColor(0.0f, 0.0f, 1.0f, 1.0f))));
  for (const bool smaller : {false, true}) {
    LayerDrawing drawing;
    auto *picture = drawing.add<PhShaderPictureNode>();
    auto *pass = drawing.add<PhShaderPassNode>();
    drawing.wire(picture, "color", pass, "color");
    auto *code = coded(drawing, std::string("float3 main(float2 uv, Picture "
                                            "source)\n{ return "
                                            "source.SampleLevel(uv, ") +
                                    (smaller ? "6.0" : "0.0") + ").rgb; }");
    drawing.wire(pass, "picture", code, "source");
    drawing.wire(code, "out", drawing.output, "color");
    show(drawing);
    EXPECT_EQ(graph->program()->passes[0].mipmaps, smaller);
    const PhColor left = this->picture().getPixel(4, 30);
    EXPECT_NEAR(left.r, smaller ? 0.5f : 1.0f, 0.02f);
    EXPECT_NEAR(left.b, smaller ? 0.5f : 0.0f, 0.02f);
  }
}

// At the node, and at the line the person wrote, whichever shader it is in.
TEST_F(PhLayerShaderRender, CodeSaysWhereItIsWrong) {
  LayerDrawing drawing;
  auto *fine = coded(drawing, "#define PI 3.0\nfloat4 main(float2 uv)\n"
                              "{ return PI * uv.x; }");
  auto *wrong = coded(drawing, "// one\n"
                               "float4 main(float3 color,\n"
                               "            float amount = nothing)\n"
                               "{\n"
                               "    float x = color.r\n"
                               "    return x * amount;\n"
                               "}\n");
  auto *pass = drawing.add<PhShaderPassNode>();
  auto *read = drawing.add<PhShaderSampleNode>();
  drawing.wire(fine, "out", wrong, "color");
  drawing.wire(wrong, "out", pass, "color");
  drawing.wire(pass, "picture", read, "picture");
  drawing.wire(read, "color", drawing.output, "color");
  graph->setModel(drawing.model());
  ASSERT_TRUE(graph->waitBuilt(30s));
  const auto issues = graph->issues();
  ASSERT_FALSE(issues.empty());
  EXPECT_EQ(issues[0].node, wrong->id());
  EXPECT_TRUE(issues[0].message.starts_with("Line 5: ")) << text(issues);

  wrong->setCode("float4 main(float3 color,\n"
                 "            float amount = nothing)\n"
                 "{ return color.r * amount; }\n");
  graph->setModel(drawing.model());
  ASSERT_TRUE(graph->waitBuilt(30s));
  const auto others = graph->issues();
  ASSERT_FALSE(others.empty());
  EXPECT_EQ(others[0].node, wrong->id());
  EXPECT_TRUE(others[0].message.starts_with("Line 2: ")) << text(others);
}

// Each has its own names, though both are in one shader; two alike as well.
TEST_F(PhLayerShaderRender, CodesKeepOutOfEachOthersWay) {
  LayerDrawing drawing;
  const char *kFirst = "#define AMOUNT 0.25\n#define at 3\n"
                       "static const float kSame = AMOUNT;\n"
                       "float same() { return kSame; }\n"
                       "float main(float x) { return x + same(); }";
  auto *a = coded(drawing, kFirst);
  auto *b = coded(drawing, kFirst);
  auto *c =
      coded(drawing, "static const float kSame = 0.4;\n"
                     "float same() { return kSame; }\n"
                     "float AMOUNT(float x) { return x; }\n"
                     "float main(float x) { return AMOUNT(x) + same(); }");
  drawing.wire(a, "out", b, "x");
  drawing.wire(b, "out", c, "x");
  drawing.wire(c, "out", drawing.output, "color");
  show(drawing);
  EXPECT_COLOR(center(), 0.9f, 0.9f, 0.9f);
}

// No white, nor black, rectangle where the picture is still to come.
TEST_F(PhLayerShaderRender, PassesWaitForThePicture) {
  canvas->setBackgroundColor(PhColor(0.2f, 0.4f, 0.6f, 1.0f));
  sprite = std::make_shared<PhSpriteLayerComponent>();
  layer->addComponent(sprite);
  LayerDrawing drawing;
  blurred(drawing, 12.0f);
  show(drawing);
  EXPECT_COLOR(center(), 0.2f, 0.4f, 0.6f);

  // One that has it at the last moment, and is after the graph on the layer.
  layer->removeComponent(sprite.get());
  auto late = std::make_shared<LateSource>();
  late->texture = flatTexture(PhColor(0.9f, 0.1f, 0.3f, 1.0f));
  layer->addComponent(late);
  EXPECT_COLOR(center(), 0.9f, 0.1f, 0.3f);
}

// Until there is a shader: the picture, and without one nothing at all rather
// than a white rectangle across the show.
TEST_F(PhLayerShaderRender, WithoutAShaderItIsThePictureOrNothing) {
  ASSERT_FALSE(graph->program());
  EXPECT_COLOR(center(), 0.0f, 0.0f, 0.0f);
  addPicture();
  const PhByteArray shown = stored();
  drawn->setEnabled(false);
  EXPECT_EQ(furthest(shown, stored(), false), 0);

  // Nor does a graph that reads a picture where there is none.
  layer->removeComponent(sprite.get());
  drawn->setEnabled(true);
  LayerDrawing drawing;
  auto *picture = drawing.add<PhShaderPictureNode>();
  drawing.wire(picture, "color", drawing.output, "color");
  drawing.wire(picture, "alpha", drawing.output, "opacity");
  show(drawing);
  EXPECT_COLOR(center(), 0.0f, 0.0f, 0.0f);
}

// The asset as the editor makes one, and a scene that refers to it.
TEST_F(PhLayerShaderRender, AProjectKeepsItAndWhatALayerSets) {
  const fs::path before = PhFilePath::assetsRoot();
  fs::create_directories(project.path / "assets");
  PhFilePath::setAssetsRoot(project.path / "assets");
  auto &assets = PhEngine::instance().getSubsystem<PhAssetServer>();
  const std::string path =
      PhFilePath::toUtf8(project.path / "assets" / "Glow.asset");
  ASSERT_TRUE(assets.createAsset("LayerShaderResource", path));
  auto asset =
      std::dynamic_pointer_cast<PhLayerShaderResource>(assets.openAsset(path));
  ASSERT_TRUE(asset);
  asset->load();
  ASSERT_TRUE(asset->waitBuilt(30s));
  EXPECT_TRUE(asset->program()) << asset->status().message;

  drawn->setGraph(PhRef<PhLayerShaderResource>(asset));
  drawn->setValue("amount", PhVariant(0.25));
  const PhArchive saved = PhSceneCompositeArchive::saveScene(scene);
  PhSceneComposite restored;
  ASSERT_TRUE(PhSceneCompositeArchive::loadScene(restored, saved));
  ASSERT_EQ(restored.canvases().size(), 1u);
  auto *again = restored.canvases()[0]
                    ->getChild(0)
                    ->getComponent<PhShaderGraphLayerComponent>();
  ASSERT_TRUE(again);
  EXPECT_EQ(again->graph().shared(), asset);
  const auto values = again->values().getAs<std::map<std::string, PhVariant>>();
  ASSERT_TRUE(values);
  EXPECT_EQ(values->at("amount").toDouble(), 0.25);
  PhFilePath::setAssetsRoot(before);
}

// What the editor shows of one: what it does to a picture, see-through where it
// is and in colours of its own there.
TEST_F(PhLayerShaderRender, ItsPreviewIsAPictureWithIt) {
  LayerDrawing plain;
  plain.wire(plain.add<PhShaderPictureNode>(), "color", plain.output, "color");
  show(plain);
  PhLayerShaderPreview preview;
  const auto picture = preview.render(graph, 160);
  ASSERT_TRUE(picture);
  EXPECT_EQ(picture->width(), 160);
  EXPECT_EQ(picture->height(), 90);
  const PhColor disc = picture->getPixel(43, 40);
  EXPECT_GT(disc.r, 0.9f);
  EXPECT_EQ(disc.a, 1.0f);
  EXPECT_GT(picture->getPixel(4, 2).r, picture->getPixel(4, 87).r + 0.3f)
      << "the right way up";

  LayerDrawing inverted;
  auto *less = inverted.add<PhShaderMathNode>();
  less->setOperation(PhShaderMathNode::Operation::Subtract);
  less->setProperty("a", PhVariant(1.0));
  inverted.wire(inverted.add<PhShaderPictureNode>(), "color", less, "b");
  inverted.wire(less, "out", inverted.output, "color");
  inverted.output->setOpacity(0.5f);
  show(inverted);
  const auto changed = preview.render(graph, 160);
  ASSERT_TRUE(changed);
  for (const auto &[x, y] : {std::pair{4, 2}, {43, 40}, {80, 80}}) {
    const PhColor before = picture->getPixel(x, y);
    const PhColor after = changed->getPixel(x, y);
    EXPECT_NEAR(after.r, 1.0f - before.r, 0.02f) << x << "," << y;
    EXPECT_NEAR(after.g, 1.0f - before.g, 0.02f) << x << "," << y;
    EXPECT_NEAR(after.a, 0.5f, 0.01f) << x << "," << y;
  }
}

// An export compiles every layer shader of the project, opened here or not, and
// stops at one that does not.
TEST_F(PhLayerShaderRender, AnExportHasItsShaders) {
  auto &engine = PhEngine::instance();
  const std::string root = PhFilePath::toUtf8(project.path);
  ASSERT_TRUE(PhProject::create(root, "Show"));
  ASSERT_TRUE(
      engine.openProject(PhFilePath::toUtf8(project.path / "phantom.toml")));
  auto &assets = engine.getSubsystem<PhAssetServer>();
  const auto pathOf = [&](const char *name) {
    return PhFilePath::toUtf8(project.path / "assets" /
                              (std::string(name) + ".asset"));
  };
  ASSERT_TRUE(assets.createAsset("LayerShaderResource", pathOf("Glow")));
  const std::string folder =
      ".phantom/shaders/" + PhPluginManifest::platformTag();
  const auto shaders = [&] {
    int count = 0;
    std::error_code error;
    for (const auto &entry : fs::recursive_directory_iterator(
             project.path / PhFilePath::fromUtf8(folder), error))
      count +=
          entry.path().filename().string().find(".frag.") != std::string::npos;
    return count;
  };
  const PhExportReport good = phPlanExport();
  EXPECT_TRUE(good.succeeded) << ::testing::PrintToString(good.errors);
  EXPECT_EQ(shaders(), 1);

  // Its thumbnail, as the asset browser asks for it.
  const PhAsset *asset = assets.findByPath(pathOf("Glow"));
  ASSERT_TRUE(asset);
  PhLayerShaderPreviewProvider provider;
  const auto thumbnail = provider.generate(*asset, "", 128);
  ASSERT_TRUE(thumbnail);
  EXPECT_EQ(thumbnail->width(), 128);

  ASSERT_TRUE(assets.createAsset("LayerShaderResource", pathOf("Broken")));
  auto broken = std::dynamic_pointer_cast<PhLayerShaderResource>(
      assets.openAsset(pathOf("Broken")));
  ASSERT_TRUE(broken);
  broken->load();
  broken->setModel(Drawing(kFamily).model()); // no output
  const PhExportReport bad = phPlanExport();
  EXPECT_FALSE(bad.succeeded);
  ASSERT_EQ(bad.errors.size(), 1u) << ::testing::PrintToString(bad.errors);
  EXPECT_NE(bad.errors[0].find("Broken"), std::string::npos) << bad.errors[0];
  engine.closeProject();
}

// A scene that holds still is drawn again for a new shader, once.
TEST_F(PhLayerShaderRender, ANewShaderIsAskedToBeSeenOnce) {
  scene.load();
  LayerDrawing drawing;
  show(drawing);
  EXPECT_TRUE(scene.hasLiveContent());
  scene.updateContent();
  EXPECT_FALSE(scene.hasLiveContent());

  drawing.wire(drawing.add<PhShaderTimeNode>(), "sine", drawing.output,
               "opacity");
  show(drawing);
  // One that comes after the question is not taken for seen.
  scene.updateContent();
  EXPECT_TRUE(scene.hasLiveContent());
  scene.updateContent();
  EXPECT_TRUE(scene.hasLiveContent()) << "it reads the clock";
}

TEST_F(PhLayerShaderRender, ItsFirstDrawDoesNotWaitForThePipeline) {
  LayerDrawing drawing;
  center();
  for (int i = 1; i <= 3; ++i) {
    drawing.output->setColor(PhColor(0.25f * i, 0.5f, 0.1f, 1.0f));
    const auto edited = std::chrono::steady_clock::now();
    show(drawing);
    const auto built = std::chrono::steady_clock::now();
    EXPECT_COLOR(center(), 0.25f * i, 0.5f, 0.1f);
    const auto seen = std::chrono::steady_clock::now();
    const auto ms = [](auto time) {
      return std::chrono::duration<double, std::milli>(time).count();
    };
    printf("built in %.1f ms, drawn and read back in %.1f ms\n",
           ms(built - edited), ms(seen - built));
  }
}

// ── Putting pictures together ────────────────────────────────────────────────

namespace {

// A colour as a layer sets one.
PhVariant listed(const PhColor &color) {
  auto numbers = std::make_shared<std::vector<PhVariant>>();
  for (const float number : {color.r, color.g, color.b, color.a})
    numbers->push_back(PhVariant(number));
  return PhVariant(numbers);
}

} // namespace

// Each mode as image editors have it, on colours that take every branch.
TEST_F(PhLayerShaderRender, ABlendIsWhatImageEditorsDo) {
  using Mode = PhShaderBlendNode::Mode;
  const auto screen = [](float b, float t) { return b + t - b * t; };
  const auto hard = [&](float b, float t) {
    return t <= 0.5f ? 2.0f * b * t : screen(b, 2.0f * t - 1.0f);
  };
  const std::vector<std::pair<Mode, std::function<float(float, float)>>> modes{
      {Mode::Normal, [](float, float t) { return t; }},
      {Mode::Add, [](float b, float t) { return b + t; }},
      {Mode::Subtract, [](float b, float t) { return b - t; }},
      {Mode::Multiply, [](float b, float t) { return b * t; }},
      {Mode::Screen, screen},
      {Mode::Overlay, [&](float b, float t) { return hard(t, b); }},
      {Mode::SoftLight,
       [](float b, float t) {
         if (t <= 0.5f)
           return b - (1.0f - 2.0f * t) * b * (1.0f - b);
         const float d =
             b <= 0.25f ? ((16.0f * b - 12.0f) * b + 4.0f) * b : std::sqrt(b);
         return b + (2.0f * t - 1.0f) * (d - b);
       }},
      {Mode::HardLight, hard},
      {Mode::ColorDodge,
       [](float b, float t) {
         return b <= 0.0f ? 0.0f : t >= 1.0f ? 1.0f : b / (1.0f - t);
       }},
      {Mode::ColorBurn,
       [](float b, float t) {
         return b >= 1.0f ? 1.0f : t <= 0.0f ? 0.0f : 1.0f - (1.0f - b) / t;
       }},
      {Mode::Darken, [](float b, float t) { return std::min(b, t); }},
      {Mode::Lighten, [](float b, float t) { return std::max(b, t); }},
      {Mode::Difference, [](float b, float t) { return std::abs(b - t); }},
      {Mode::Exclusion, [](float b, float t) { return b + t - 2.0f * b * t; }},
  };
  const std::vector<std::pair<PhColor, PhColor>> pairs{
      {PhColor(0.2f, 0.4f, 0.8f), PhColor(0.7f, 0.3f, 0.6f)},
      {PhColor(0.0f, 1.0f, 0.6f), PhColor(1.0f, 0.0f, 0.2f)},
  };
  LayerDrawing drawing;
  auto *base = drawing.add<PhShaderColorNode>();
  auto *top = drawing.add<PhShaderColorNode>();
  base->setParameter("base");
  top->setParameter("top");
  auto *blend = drawing.add<PhShaderBlendNode>();
  drawing.wire(base, "color", blend, "base");
  drawing.wire(top, "color", blend, "top");
  drawing.wire(blend, "color", drawing.output, "color");
  for (const auto &[mode, expected] : modes) {
    blend->setMode(mode);
    show(drawing);
    for (const auto &[b, t] : pairs) {
      SCOPED_TRACE(static_cast<int>(mode));
      drawn->setValue("base", listed(b));
      drawn->setValue("top", listed(t));
      EXPECT_COLOR(center(), std::clamp(expected(b.r, t.r), 0.0f, 1.0f),
                   std::clamp(expected(b.g, t.g), 0.0f, 1.0f),
                   std::clamp(expected(b.b, t.b), 0.0f, 1.0f));
    }
  }
}

// Where only one of the two is there, it is that one; where neither is,
// nothing.
TEST_F(PhLayerShaderRender, ABlendIsOnlyWhereBothAre) {
  LayerDrawing drawing;
  auto *blend = drawing.add<PhShaderBlendNode>();
  blend->setMode(PhShaderBlendNode::Mode::Multiply);
  blend->setBase(PhColor(0.8f, 0.8f, 0.8f, 1.0f));
  blend->setTop(PhColor(0.5f, 0.5f, 0.5f, 1.0f));
  drawing.wire(blend, "color", drawing.output, "color");
  drawing.wire(blend, "alpha", drawing.output, "opacity");
  struct Case {
    float base, top, amount, shown;
  };
  // Over black, so what is shown is the colour times the alpha.
  for (const auto &[base, top, amount, shown] :
       {Case{1.0f, 1.0f, 1.0f, 0.4f}, Case{1.0f, 0.0f, 1.0f, 0.8f},
        Case{0.0f, 1.0f, 1.0f, 0.5f}, Case{0.0f, 0.0f, 1.0f, 0.0f},
        Case{1.0f, 1.0f, 0.0f, 0.8f}, Case{1.0f, 1.0f, 0.5f, 0.6f},
        // Both by half: a quarter of each alone, a quarter of both.
        Case{0.5f, 0.5f, 1.0f, 0.2f + 0.125f + 0.1f}}) {
    blend->setBaseAlpha(base);
    blend->setTopAlpha(top);
    blend->setAmount(amount);
    show(drawing);
    SCOPED_TRACE(std::to_string(base) + " " + std::to_string(top) + " " +
                 std::to_string(amount));
    EXPECT_COLOR(center(), shown, shown, shown);
  }
}

// The screen goes, its shadows too; other hues, greys and skin stay as they
// are, and what has the screen's light on it loses that.
TEST_F(PhLayerShaderRender, AChromaKeyTakesOutItsColor) {
  LayerDrawing drawing;
  auto *color = drawing.add<PhShaderColorNode>();
  color->setParameter("color");
  auto *key = drawing.add<PhShaderChromaKeyNode>();
  key->setKey(PhColor(0.1f, 0.7f, 0.2f, 1.0f));
  drawing.wire(color, "color", key, "color");
  drawing.wire(key, "alpha", drawing.output, "color");
  show(drawing);
  const auto kept = [&](float r, float g, float b) {
    drawn->setValue("color", listed(PhColor(r, g, b, 1.0f)));
    return center().r;
  };
  EXPECT_EQ(kept(0.1f, 0.7f, 0.2f), 0.0f);
  EXPECT_EQ(kept(0.05f, 0.35f, 0.1f), 0.0f) << "a shadow";
  EXPECT_EQ(kept(0.2f, 0.8f, 0.3f), 0.0f) << "a brighter place";
  EXPECT_EQ(kept(0.9f, 0.7f, 0.6f), 1.0f) << "skin";
  EXPECT_EQ(kept(0.0f, 0.0f, 0.0f), 1.0f);
  EXPECT_EQ(kept(0.5f, 0.5f, 0.5f), 1.0f);
  EXPECT_EQ(kept(1.0f, 1.0f, 0.0f), 1.0f) << "yellow";
  EXPECT_EQ(kept(0.0f, 0.6f, 1.0f), 1.0f) << "blue";
  const float half = kept(0.4f, 0.6f, 0.4f);
  EXPECT_GT(half, 0.05f);
  EXPECT_LT(half, 0.95f);

  // A grey is no colour to take out.
  key->setKey(PhColor(0.5f, 0.5f, 0.5f, 1.0f));
  show(drawing);
  EXPECT_EQ(kept(0.1f, 0.7f, 0.2f), 1.0f);

  key->setKey(PhColor(0.1f, 0.7f, 0.2f, 1.0f));
  LayerDrawing spill;
  auto *lit = spill.add<PhShaderChromaKeyNode>();
  lit->setKey(PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  lit->setColor(PhColor(0.5f, 0.6f, 0.5f, 1.0f));
  spill.wire(lit, "color", spill.output, "color");
  show(spill);
  const PhColor clean = center();
  EXPECT_NEAR(clean.r, clean.g, 0.01f);
  EXPECT_NEAR(clean.b, clean.g, 0.01f);
  EXPECT_NEAR(clean.g, 0.5587f, 0.01f) << "as bright as it was";
  lit->setSpill(0.0f);
  show(spill);
  EXPECT_COLOR(center(), 0.5f, 0.6f, 0.5f);
  lit->setSpill(1.0f);
  lit->setColor(PhColor(0.9f, 0.7f, 0.6f, 1.0f));
  show(spill);
  EXPECT_COLOR(center(), 0.9f, 0.7f, 0.6f);
}

TEST_F(PhLayerShaderRender, ALumaKeyTakesOutTheDark) {
  LayerDrawing drawing;
  auto *key = drawing.add<PhShaderLumaKeyNode>();
  key->setThreshold(0.5f);
  key->setSoftness(0.2f);
  key->setAlpha(0.8f);
  drawing.wire(key, "alpha", drawing.output, "color");
  for (const bool invert : {false, true}) {
    key->setInvert(invert);
    for (const auto &[level, kept] :
         {std::pair{0.3f, 0.0f}, {0.5f, 0.5f}, {0.7f, 1.0f}}) {
      key->setColor(PhColor(level, level, level, 1.0f));
      show(drawing);
      EXPECT_NEAR(center().r, 0.8f * (invert ? 1.0f - kept : kept), 0.01f)
          << level;
    }
  }
}

namespace {

// White, but for its left half.
std::shared_ptr<PhImageTextureResource> halfWhite(const PhColor &left) {
  auto image = std::make_shared<PhImage>(kSize, kSize, PhPixelFormat::RGBA8);
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x)
      image->setPixel(x, y,
                      x < kSize / 2 ? left : PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->pushImage(std::move(image));
  texture->update();
  return texture;
}

} // namespace

// To the right and up, by as many of the layer's pixels as it says.
TEST_F(PhLayerShaderRender, ADisplaceMovesByItsMap) {
  addPicture();
  auto image = std::make_shared<PhImage>(kSize, kSize, PhPixelFormat::RGBA8);
  image->fill(0, 0, 0, 255);
  image->setPixel(20, 30, PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  auto dot = std::make_shared<PhImageTextureResource>();
  dot->pushImage(std::move(image));
  dot->update();
  sprite->setTexture(PhRef<PhTextureResource>(dot));

  LayerDrawing drawing;
  auto *displace = drawing.add<PhShaderDisplaceNode>();
  displace->setAmount(16.0f);
  auto *read = drawing.add<PhShaderPictureNode>();
  drawing.wire(displace, "uv", read, "uv");
  drawing.wire(read, "color", drawing.output, "color");
  struct Case {
    PhVector2f map;
    int x, y;
  };
  for (const auto &[map, x, y] :
       {Case{{0.5f, 0.5f}, 20, 30}, Case{{1.0f, 0.5f}, 28, 30},
        Case{{0.5f, 1.0f}, 20, 22}, Case{{0.0f, 0.25f}, 12, 34}}) {
    displace->setMap(map);
    show(drawing);
    EXPECT_GT(picture().getPixel(x, y).r, 0.98f) << map.x() << "," << map.y();
  }
}

// One where the picture goes from one thing to another, whether that is a
// colour, a brightness or being there at all.
TEST_F(PhLayerShaderRender, AnEdgeIsWhereThePictureChanges) {
  addPicture();
  LayerDrawing drawing;
  auto *edge = drawing.add<PhShaderEdgeNode>();
  drawing.wire(edge, "edge", drawing.output, "color");
  show(drawing);
  for (const PhColor &left :
       {PhColor(0.0f, 0.0f, 0.0f, 1.0f), PhColor(1.0f, 1.0f, 1.0f, 0.0f),
        PhColor(1.0f, 0.0f, 1.0f, 1.0f)}) {
    sprite->setTexture(PhRef<PhTextureResource>(halfWhite(left)));
    const PhImage image = picture();
    for (const int y : {0, kSize / 2, kSize - 1}) {
      EXPECT_NEAR(image.getPixel(kSize / 2 - 1, y).r, 1.0f, 0.01f) << y;
      EXPECT_NEAR(image.getPixel(kSize / 2, y).r, 1.0f, 0.01f) << y;
      for (const int x : {0, kSize / 2 - 2, kSize / 2 + 1, kSize - 1})
        EXPECT_EQ(image.getPixel(x, y).r, 0.0f) << x << "," << y;
    }
  }
  // Wider, and of a picture on a wire.
  edge->setReach(3.0f);
  auto *pass = drawing.add<PhShaderPassNode>();
  auto *read = drawing.add<PhShaderPictureNode>();
  drawing.wire(read, "color", pass, "color");
  drawing.wire(pass, "picture", edge, "picture");
  show(drawing);
  const PhImage wide = picture();
  EXPECT_NEAR(wide.getPixel(kSize / 2 - 3, 9).r, 1.0f, 0.01f);
  EXPECT_NEAR(wide.getPixel(kSize / 2 + 2, 9).r, 1.0f, 0.01f);
  EXPECT_EQ(wide.getPixel(kSize / 2 - 4, 9).r, 0.0f);
  EXPECT_EQ(wide.getPixel(kSize / 2 + 3, 9).r, 0.0f);
}

// ── A whole canvas ───────────────────────────────────────────────────────────

namespace {

// Its layer is drawn as any other is, and what is tried is on the canvas.
class PhCanvasEffectRender : public PhLayerShaderRender {
protected:
  PhLayer *canvasLayer() const { return layer->parent(); }

  void SetUp() override {
    PhLayerShaderRender::SetUp();
    if (_engineReady)
      layer->removeComponent(drawn.get());
  }

  std::shared_ptr<PhCanvasEffectLayerComponent> effect(const Drawing &drawing) {
    auto shader = std::make_shared<PhLayerShaderResource>();
    shader->setModel(drawing.model());
    EXPECT_TRUE(shader->waitBuilt(30s));
    EXPECT_TRUE(shader->program()) << shader->status().message;
    auto component = std::make_shared<PhCanvasEffectLayerComponent>();
    component->setGraph(PhRef<PhLayerShaderResource>(shader));
    canvasLayer()->addComponent(component);
    return component;
  }
};

// The picture as it is.
void plain(LayerDrawing &drawing) {
  auto *picture = drawing.add<PhShaderPictureNode>();
  drawing.wire(picture, "color", drawing.output, "color");
  drawing.wire(picture, "alpha", drawing.output, "opacity");
}

// The picture, and one number.
void working(LayerDrawing &drawing, PhShaderMathNode::Operation operation,
             float number) {
  auto *picture = drawing.add<PhShaderPictureNode>();
  auto *math = drawing.add<PhShaderMathNode>();
  math->setOperation(operation);
  math->setB(number);
  drawing.wire(picture, "color", math, "a");
  drawing.wire(math, "out", drawing.output, "color");
}

using Operation = PhShaderMathNode::Operation;

} // namespace

// The canvas as it was, whatever is behind it, whichever way it is reached: by
// one effect, by several, by one with passes.
TEST_F(PhCanvasEffectRender, OneThatDoesNothingLeavesTheCanvas) {
  addPicture();
  layer->setSize({40.0f, 30.0f});
  layer->setPosition({5.0f, 8.0f});
  layer->setOpacity(0.75f);
  LayerDrawing straight, passed;
  plain(straight);
  drawThroughAPass(passed);
  const std::vector effects{effect(straight), effect(passed), effect(straight)};
  for (const auto mode : {PhSceneColorMode::Sdr, PhSceneColorMode::Hdr})
    for (const float behind : {1.0f, 0.0f, 0.5f}) {
      scene.setColorMode(mode);
      canvas->setBackgroundColor(PhColor(0.2f, 0.6f, 0.4f, behind));
      for (const auto &each : effects)
        each->setEnabled(false);
      const PhByteArray without = stored();
      for (const auto &each : effects) {
        each->setEnabled(true);
        const bool half = mode == PhSceneColorMode::Hdr;
        const int most = furthest(without, stored(), half);
        EXPECT_GE(most, 0);
        EXPECT_LE(most, half ? 24 : 2) << behind;
      }
    }
}

// Text and shapes bring no picture that a graph on their own layer could read;
// the background is there too. Its UV is the canvas's, from the top left.
TEST_F(PhCanvasEffectRender, ItIsOfAllThereIsOnTheCanvas) {
  canvas->setBackgroundColor(PhColor(0.2f, 0.0f, 0.0f, 1.0f));
  layer->removeComponent(renderer);
  auto *shape = canvasLayer()->addChild(std::make_unique<PhLayer>("Shape"));
  shape->setSize({kSize / 2.0f, kSize / 2.0f});
  shape->setPosition({-kSize / 4.0f, kSize / 4.0f}); // the top left
  auto vector = std::make_shared<PhShapeLayerComponent>();
  vector->setFillColor(PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  shape->addComponent(vector);
  shape->addComponent(std::make_shared<PhRendererLayerComponent>());
  vector->onUpdateContent();
  const PhColor before = picture().getPixel(kSize / 4, kSize / 4);
  ASSERT_GT(before.g, 0.95f) << "the shape is not there";

  LayerDrawing inverted;
  auto *less = inverted.add<PhShaderMathNode>();
  less->setOperation(Operation::Subtract);
  less->setA(1.0f);
  inverted.wire(inverted.add<PhShaderPictureNode>(), "color", less, "b");
  inverted.wire(less, "out", inverted.output, "color");
  const auto first = effect(inverted);
  PhImage image = picture();
  EXPECT_COLOR(image.getPixel(kSize / 4, kSize / 4), 1.0f, 0.0f, 1.0f);
  EXPECT_COLOR(image.getPixel(kSize - 4, kSize - 4), 0.8f, 1.0f, 1.0f);

  first->setEnabled(false);
  LayerDrawing where;
  where.wire(where.add<PhShaderUvNode>(), "uv", where.output, "color");
  effect(where);
  image = picture();
  EXPECT_NEAR(image.getPixel(8, 0).r, 8.5f / kSize, 0.01f);
  EXPECT_LT(image.getPixel(8, 0).g, 0.02f);
  EXPECT_GT(image.getPixel(8, kSize - 1).g, 0.98f);
}

TEST_F(PhCanvasEffectRender, EachWorksOnWhatTheOneBeforeCameTo) {
  renderer->setTint(PhColor(0.4f, 0.4f, 0.4f, 1.0f));
  LayerDrawing times, plus;
  working(times, Operation::Multiply, 0.5f);
  working(plus, Operation::Add, 0.3f);
  const auto first = effect(times);
  const auto second = effect(plus);
  EXPECT_COLOR(center(), 0.5f, 0.5f, 0.5f);
  const auto third = effect(times);
  EXPECT_COLOR(center(), 0.25f, 0.25f, 0.25f);
  third->setEnabled(false);
  ASSERT_TRUE(canvasLayer()->moveComponent(second.get(), 0));
  EXPECT_COLOR(center(), 0.35f, 0.35f, 0.35f);
  second->setEnabled(false);
  first->setEnabled(false);
  EXPECT_COLOR(center(), 0.4f, 0.4f, 0.4f);
}

// An output shows no holes that an effect made; a canvas that is there to be
// put over something has them.
TEST_F(PhCanvasEffectRender, WhatItLeavesOutIsTheBackground) {
  LayerDrawing gone;
  gone.output->setColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  gone.output->setOpacity(0.5f);
  effect(gone);
  canvas->setBackgroundColor(PhColor(0.2f, 0.0f, 0.4f, 1.0f));
  EXPECT_COLOR(center(), 0.6f, 0.5f, 0.7f);
  EXPECT_EQ(center().a, 1.0f);
  for (const float behind : {0.0f, 0.5f}) {
    canvas->setBackgroundColor(PhColor(0.2f, 0.0f, 0.4f, behind));
    EXPECT_COLOR(center(), 0.5f, 0.5f, 0.5f); // premultiplied
    EXPECT_NEAR(center().a, 0.5f, 0.01f);
  }
}

// Light comes last: of what an effect made bright, and not of what it hid.
TEST_F(PhCanvasEffectRender, AGlowIsOfWhatTheyCameTo) {
  layer->setSize({16.0f, 16.0f});
  renderer->setTint(PhColor(0.2f, 0.2f, 0.2f, 1.0f));
  const auto glow = std::make_shared<PhGlowLayerComponent>();
  canvasLayer()->addComponent(glow);
  const auto beside = [&] { return picture().getPixel(kSize / 2 + 14, 32).r; };
  EXPECT_EQ(beside(), 0.0f);
  LayerDrawing brighter;
  working(brighter, Operation::Multiply, 5.0f);
  const auto effects = effect(brighter);
  EXPECT_GT(beside(), 0.03f);
  LayerDrawing dark;
  working(dark, Operation::Multiply, 0.0f);
  effect(dark);
  EXPECT_EQ(beside(), 0.0f);
}

TEST_F(PhCanvasEffectRender, ItGoesOnFromFrameToFrame) {
  LayerDrawing drawing;
  counting(drawing, 0.1f);
  const auto component = effect(drawing);
  double now = 0.0;
  const auto next = [&] {
    scene.advanceContent(now += 1.0 / 60.0);
    return center();
  };
  EXPECT_TRUE(component->hasLiveContent());
  EXPECT_COLOR(next(), 0.1f, 0.1f, 0.1f);
  EXPECT_COLOR(next(), 0.2f, 0.2f, 0.2f);
  EXPECT_COLOR(center(), 0.2f, 0.2f, 0.2f);
  EXPECT_COLOR(next(), 0.3f, 0.3f, 0.3f);
  component->reset();
  EXPECT_COLOR(next(), 0.1f, 0.1f, 0.1f);
  scene.start();
  EXPECT_COLOR(next(), 0.1f, 0.1f, 0.1f);
  scene.stop();
  EXPECT_COLOR(next(), 0.1f, 0.1f, 0.1f);
}

// While it is compiled, or has an error, the show goes on without it.
TEST_F(PhCanvasEffectRender, WithoutAShaderItChangesNothing) {
  renderer->setTint(PhColor(0.4f, 0.4f, 0.4f, 1.0f));
  auto none = std::make_shared<PhCanvasEffectLayerComponent>();
  canvasLayer()->addComponent(none);
  EXPECT_COLOR(center(), 0.4f, 0.4f, 0.4f);
  LayerDrawing times;
  working(times, Operation::Multiply, 0.5f);
  effect(times);
  EXPECT_COLOR(center(), 0.2f, 0.2f, 0.2f);
  ASSERT_TRUE(canvasLayer()->moveComponent(
      none.get(), canvasLayer()->allComponents().size() - 1));
  EXPECT_COLOR(center(), 0.2f, 0.2f, 0.2f);
}

TEST_F(PhCanvasEffectRender, ASceneKeepsWhatItSets) {
  LayerDrawing times;
  working(times, Operation::Multiply, 0.5f);
  effect(times)->setValue("amount", PhVariant(0.25));
  effect(times)->setValue("amount", PhVariant(0.75));
  const PhArchive saved = PhSceneCompositeArchive::saveScene(scene);
  PhSceneComposite restored;
  ASSERT_TRUE(PhSceneCompositeArchive::loadScene(restored, saved));
  ASSERT_EQ(restored.canvases().size(), 1u);
  std::vector<double> amounts;
  for (auto *component : restored.canvases()[0]->allComponents())
    if (auto *each = dynamic_cast<PhCanvasEffectLayerComponent *>(component))
      if (const auto values =
              each->values().getAs<std::map<std::string, PhVariant>>())
        amounts.push_back(values->at("amount").toDouble());
  EXPECT_EQ(amounts, (std::vector<double>{0.25, 0.75}));
}

// ── Effects ──────────────────────────────────────────────────────────────────

namespace {

std::shared_ptr<PhImageTextureResource>
textureOf(const std::function<PhColor(int, int)> &at) {
  auto image = std::make_shared<PhImage>(kSize, kSize, PhPixelFormat::RGBA8);
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x)
      image->setPixel(x, y, at(x, y));
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->pushImage(std::move(image));
  texture->update();
  return texture;
}

// An effect alone, on the layer's picture.
template <typename T, typename Set> void only(LayerDrawing &drawing, Set set) {
  auto *effect = drawing.add<T>();
  set(*effect);
  drawing.wire(effect, "color", drawing.output, "color");
  drawing.wire(effect, "alpha", drawing.output, "opacity");
}

// Dark on the left and bright on the right, with noise in both.
PhColor noisyHalves(int x, int y) {
  const float noise = (x * 7 + y * 13) % 5 * 0.02f - 0.04f;
  const float level = (x < kSize / 2 ? 0.25f : 0.75f) + noise;
  return {level, level, level, 1.0f};
}
float spreadIn(const PhImage &picture, int from, int to) {
  float least = 1.0f, most = 0.0f;
  for (int y = 16; y < 48; ++y)
    for (int x = from; x < to; ++x) {
      least = std::min(least, picture.getPixel(x, y).r);
      most = std::max(most, picture.getPixel(x, y).r);
    }
  return most - least;
}

} // namespace

namespace {

// One that mixes the channels up, and does not go straight in any of them.
PhColorLut oddTable(int size) {
  PhColorLut lut = PhColorLut::identity(size);
  for (int b = 0; b < size; ++b)
    for (int g = 0; g < size; ++g)
      for (int r = 0; r < size; ++r) {
        const float x = lut.inputAt(r), y = lut.inputAt(g), z = lut.inputAt(b);
        lut.setEntry(r, g, b,
                     PhColor(1.0f - 0.8f * z * z, 0.1f + 0.8f * x * y,
                             0.5f + 0.4f * std::sin(5.0f * y + z), 1.0f));
      }
  return lut;
}

// Four steps of each channel, all with all.
PhColor allColors(int x, int y) {
  const int cell = y / 8 * 8 + x / 8;
  return {static_cast<float>(cell % 4) / 3.0f,
          static_cast<float>(cell / 4 % 4) / 3.0f,
          static_cast<float>(cell / 16) / 3.0f, 1.0f};
}

} // namespace

// As it is looked up outside a shader, however large the table is.
TEST_F(PhLayerShaderRender, ATableChangesColorsAsItSays) {
  addPicture();
  sprite->setTexture(PhRef<PhTextureResource>(textureOf(allColors)));
  LayerDrawing drawing;
  auto *seen = drawing.add<PhShaderPictureNode>();
  auto *node = drawing.add<PhShaderLutNode>();
  auto *amount = drawing.add<PhShaderFloatNode>();
  node->setLut("grade");
  amount->setParameter("amount");
  amount->setValue(1.0f);
  drawing.wire(seen, "color", node, "color");
  drawing.wire(amount, "out", node, "amount");
  drawing.wire(node, "color", drawing.output, "color");
  show(drawing);
  const auto expectLooked = [&](const PhColorLut &lut, float share) {
    const PhImage now = picture();
    for (int y = 4; y < kSize; y += 8)
      for (int x = 4; x < kSize; x += 8) {
        const PhColor from = allColors(x, y);
        const PhColor to = lut.isValid() ? lut.sample(from) : from;
        SCOPED_TRACE(std::format("{} {}", x, y));
        EXPECT_COLOR(now.getPixel(x, y), std::lerp(from.r, to.r, share),
                     std::lerp(from.g, to.g, share),
                     std::lerp(from.b, to.b, share));
      }
  };
  // None is given, and then one that has not been read.
  expectLooked({}, 1.0f);
  EXPECT_EQ(drawn->luts(), (PhLayerShaderComponent::Luts{{"grade", nullptr}}));
  auto lut = std::make_shared<PhColorLutResource>();
  const PhLease<PhColorLutResource> use(lut);
  drawn->setLut("grade", lut);
  expectLooked({}, 1.0f);
  // A root that is whole, one that is not, and those beside.
  for (const int size : {2, 3, 4, 5, 16, 17, 33, 64, 65}) {
    SCOPED_TRACE(size);
    const PhColorLut table = oddTable(size);
    lut->setLut(table);
    expectLooked(table, 1.0f);
  }
  // A scene that holds still is drawn once more for another table.
  EXPECT_TRUE(drawn->hasLiveContent());
  drawn->onUpdateContent();
  EXPECT_FALSE(drawn->hasLiveContent());
  lut->setLut(oddTable(8));
  EXPECT_TRUE(drawn->hasLiveContent());
  drawn->onUpdateContent();
  EXPECT_FALSE(drawn->hasLiveContent());
  drawn->setValue("amount", PhVariant(0.25));
  expectLooked(lut->table()->lut, 0.25f);
  drawn->setLut("grade", nullptr);
  expectLooked({}, 1.0f);
}

TEST_F(PhLayerShaderRender, ATableAndATextureHaveNamesOfTheirOwn) {
  LayerDrawing drawing;
  auto *texture = drawing.add<PhShaderTextureNode>();
  auto *node = drawing.add<PhShaderLutNode>();
  texture->setTexture("same");
  node->setLut("same");
  drawing.wire(texture, "color", node, "color");
  drawing.wire(node, "color", drawing.output, "color");
  graph->setModel(drawing.model());
  ASSERT_TRUE(graph->waitBuilt(30s));
  const auto issues = graph->issues();
  ASSERT_EQ(issues.size(), 1u) << text(issues);
  EXPECT_EQ(issues[0].node, node->id());
  EXPECT_NE(issues[0].message.find("\"same\""), std::string::npos);
}

TEST_F(PhLayerShaderRender, SharpenMakesAnEdgeCrisper) {
  addPicture();
  // A slope, of four pixels.
  sprite->setTexture(PhRef<PhTextureResource>(textureOf([](int x, int) {
    const float level = 0.3f + 0.1f * std::clamp(x - 30, 0, 4);
    return PhColor(level, level, level, 1.0f);
  })));
  LayerDrawing drawing;
  only<PhShaderSharpenNode>(drawing, [](auto &node) { node.setAmount(2.0f); });
  show(drawing);
  const PhImage sharp = picture();
  EXPECT_COLOR(sharp.getPixel(10, 30), 0.3f, 0.3f, 0.3f);
  EXPECT_COLOR(sharp.getPixel(50, 30), 0.7f, 0.7f, 0.7f);
  EXPECT_COLOR(sharp.getPixel(32, 30), 0.5f, 0.5f, 0.5f);
  EXPECT_NEAR(sharp.getPixel(30, 30).r, 0.25f, 0.01f) << "darker at its foot";
  EXPECT_NEAR(sharp.getPixel(34, 30).r, 0.75f, 0.01f);
}

TEST_F(PhLayerShaderRender, BilateralAndKuwaharaSmoothButForEdges) {
  addPicture();
  sprite->setTexture(PhRef<PhTextureResource>(textureOf(noisyHalves)));
  LayerDrawing bilateral;
  only<PhShaderBilateralNode>(bilateral, [](auto &node) {
    node.setRadius(6.0f);
    node.setTolerance(0.15f);
  });
  LayerDrawing kuwahara;
  only<PhShaderKuwaharaNode>(kuwahara,
                             [](auto &node) { node.setRadius(5.0f); });
  for (const LayerDrawing *drawing : {&bilateral, &kuwahara}) {
    show(*drawing);
    const PhImage smooth = picture();
    EXPECT_LT(spreadIn(smooth, 10, 28), 0.035f) << "it was 0.08";
    EXPECT_LT(spreadIn(smooth, 36, 54), 0.035f);
    // From one pixel to the next it is still an edge.
    EXPECT_NEAR(smooth.getPixel(31, 30).r, 0.25f, 0.04f);
    EXPECT_NEAR(smooth.getPixel(32, 30).r, 0.75f, 0.04f);
  }
}

TEST_F(PhLayerShaderRender, GrowMakesLightPartsLargerOrSmaller) {
  addPicture();
  sprite->setTexture(PhRef<PhTextureResource>(textureOf([](int x, int) {
    return x >= 20 && x < 40 ? PhColor(0.8f, 0.6f, 0.4f, 1.0f)
                             : PhColor(0.2f, 0.2f, 0.2f, 1.0f);
  })));
  for (const int by : {4, -4, 0}) {
    SCOPED_TRACE(by);
    LayerDrawing drawing;
    only<PhShaderGrowNode>(drawing,
                           [&](auto &node) { node.setRadius(float(by)); });
    show(drawing);
    const PhImage grown = picture();
    EXPECT_COLOR(grown.getPixel(20 - by, 30), 0.8f, 0.6f, 0.4f);
    EXPECT_COLOR(grown.getPixel(39 + by, 30), 0.8f, 0.6f, 0.4f);
    EXPECT_COLOR(grown.getPixel(19 - by, 30), 0.2f, 0.2f, 0.2f);
    EXPECT_COLOR(grown.getPixel(40 + by, 30), 0.2f, 0.2f, 0.2f);
  }
}

TEST_F(PhLayerShaderRender, MedianTakesSpecksAwayAndLeavesEdges) {
  addPicture();
  // One in ten pixels is quite another; a mean would keep a part of it.
  const auto level = [](int x, int y) {
    const bool speck = (x * 7 + y * 3) % 10 == 0;
    return speck ? float((x + y) % 2) : x < 32 ? 0.25f : 0.75f;
  };
  sprite->setTexture(PhRef<PhTextureResource>(textureOf([&](int x, int y) {
    const float is = level(x, y);
    return PhColor(is, is, is, 1.0f);
  })));
  LayerDrawing drawing;
  only<PhShaderMedianNode>(drawing, [](auto &) {});
  show(drawing);
  const PhImage clean = picture();
  for (int y = 2; y < 62; ++y)
    for (int x = 2; x < 62; ++x) {
      std::array<float, 25> near;
      for (int i = 0; i < 25; ++i)
        near[i] = level(x + i % 5 - 2, y + i / 5 - 2);
      std::ranges::nth_element(near, near.begin() + 12);
      ASSERT_NEAR(clean.getPixel(x, y).g, near[12], 0.01f) << x << ", " << y;
      // Beside the edge specks may tip it, but there are none left.
      if (x != 31 && x != 32) {
        ASSERT_NEAR(near[12], x < 32 ? 0.25f : 0.75f, 0.01f);
      }
    }
}

TEST_F(PhLayerShaderRender, StreaksRunOutOfWhatIsBright) {
  addPicture();
  sprite->setTexture(PhRef<PhTextureResource>(textureOf([](int x, int y) {
    const float level = std::abs(x - 32) < 3 && std::abs(y - 32) < 3 ? 1.0f
                        : x < 10                                     ? 0.5f
                                                                     : 0.0f;
    return PhColor(level, level, level, 1.0f);
  })));
  LayerDrawing drawing;
  PhShaderStreaksNode *streak = nullptr;
  only<PhShaderStreaksNode>(drawing, [&](auto &node) {
    streak = &node;
    node.setLength(22.0f); // so short that it reads the picture itself
    node.setLines(1.0f);
    node.setStrength(2.0f);
  });
  show(drawing);
  const PhImage streaks = picture();
  const float near = streaks.getPixel(38, 32).g,
              far = streaks.getPixel(46, 32).g;
  EXPECT_GT(near, 0.2f);
  EXPECT_GT(far, 0.02f);
  EXPECT_LT(far, near);
  EXPECT_NEAR(streaks.getPixel(26, 32).g, near, 0.02f) << "both ways";
  EXPECT_LT(streaks.getPixel(32, 42).g, 0.01f) << "and no other";
  EXPECT_NEAR(streaks.getPixel(5, 10).g, 0.5f, 0.01f) << "not bright enough";
  EXPECT_LT(streaks.getPixel(14, 10).g, 0.01f);
  for (int x = 36; x < 60; ++x)
    EXPECT_LE(streaks.getPixel(x + 1, 32).g, streaks.getPixel(x, 32).g)
        << "without a step up at " << x;

  // Past the edge there is no more of what is bright there.
  const auto beside = [&](int left, int size) {
    sprite->setTexture(PhRef<PhTextureResource>(textureOf([&](int x, int y) {
      const bool lit = x >= left && x < left + size && y >= 32 && y < 32 + size;
      return lit ? PhColor(1.0f, 1.0f, 1.0f, 1.0f)
                 : PhColor(0.0f, 0.0f, 0.0f, 1.0f);
    })));
    return picture();
  };
  const PhImage middle = beside(32, 4), edge = beside(0, 4);
  for (int x = 5; x < 30; ++x)
    EXPECT_NEAR(edge.getPixel(x, 34).g, middle.getPixel(32 + x, 34).g, 0.01f)
        << x;
  // Nor in the smaller pictures long ones read, to a read or so.
  streak->setLength(120.0f);
  show(drawing);
  const PhImage longMiddle = beside(32, 16), longEdge = beside(0, 16);
  float there = 0.0f, here = 0.0f;
  for (int x = 16; x < 32; ++x) {
    there += longMiddle.getPixel(32 + x, 40).g;
    here += longEdge.getPixel(x, 40).g;
  }
  EXPECT_GT(there, 1.0f);
  EXPECT_NEAR(here / there, 1.0f, 0.1f);
}

TEST_F(PhLayerShaderRender, AFlareIsOnTheOtherSideAndARing) {
  addPicture();
  const auto lightAt = [&](int left, int top) {
    sprite->setTexture(PhRef<PhTextureResource>(textureOf([&](int x, int y) {
      const float level =
          std::abs(x - left) < 4 && std::abs(y - top) < 4 ? 1.0f : 0.1f;
      return PhColor(level, level, level, 1.0f);
    })));
  };
  LayerDrawing drawing;
  PhShaderLensFlareNode *flare = nullptr;
  only<PhShaderLensFlareNode>(drawing, [&](auto &node) {
    flare = &node;
    node.setGhosts(1.0f);
    node.setSpread(1.0f);
    node.setHalo(0.0f);
    node.setFringe(0.0f);
    node.setStrength(1.0f);
  });
  lightAt(48, 20);
  show(drawing);
  const PhImage one = picture();
  EXPECT_GT(one.getPixel(15, 43).g, 0.3f);
  EXPECT_NEAR(one.getPixel(48, 20).g, 1.0f, 0.01f) << "it stays there";
  EXPECT_NEAR(one.getPixel(15, 20).g, 0.1f, 0.01f);
  EXPECT_NEAR(one.getPixel(48, 43).g, 0.1f, 0.01f);

  flare->setSpread(0.5f);
  show(drawing);
  const PhImage nearer = picture();
  EXPECT_GT(nearer.getPixel(23, 38).g, 0.3f);
  EXPECT_NEAR(nearer.getPixel(12, 46).g, 0.1f, 0.02f);

  flare->setGhosts(0.0f);
  flare->setHalo(0.3f);
  lightAt(32, 32);
  show(drawing);
  const PhImage ring = picture();
  const int away = 19; // 0.3 of 64
  for (const auto &[x, y] : {std::pair{31 + away, 31},
                             {32 - away, 32},
                             {32, 32 - away},
                             {31, 31 + away},
                             {31 + 14, 31 + 14}})
    EXPECT_GT(ring.getPixel(x, y).g, 0.25f) << x << ", " << y;
  EXPECT_NEAR(ring.getPixel(62, 32).g, 0.1f, 0.02f);
  EXPECT_NEAR(ring.getPixel(41, 32).g, 0.1f, 0.02f);
}

TEST_F(PhLayerShaderRender, BlockGlitchMovesSomeBlocksAndOthersLater) {
  addPicture();
  sprite->setTexture(PhRef<PhTextureResource>(textureOf(
      [](int x, int y) { return PhColor(x / 63.0f, y / 63.0f, 0.5f, 1.0f); })));
  const auto moved = [&](float amount) {
    LayerDrawing drawing;
    only<PhShaderBlockGlitchNode>(drawing, [&](auto &node) {
      node.setAmount(amount);
      node.setBlockSize(8.0f);
    });
    show(drawing);
    const PhImage image = picture();
    int count = 0;
    for (int y = 0; y < 64; ++y)
      for (int x = 0; x < 64; ++x)
        count += std::abs(image.getPixel(x, y).g - y / 63.0f) > 0.012f;
    return count;
  };
  EXPECT_EQ(moved(0.0f), 0);
  const int some = moved(0.3f), many = moved(1.0f);
  EXPECT_GT(some, 200);
  EXPECT_LT(some, 2200);
  EXPECT_GT(many, some);
}

TEST_F(PhLayerShaderRender, RgbShiftMovesRedAndBlueApart) {
  addPicture();
  sprite->setTexture(PhRef<PhTextureResource>(textureOf([](int x, int y) {
    const float level = x == 32 && y == 32 ? 1.0f : 0.0f;
    return PhColor(level, level, level, 1.0f);
  })));
  LayerDrawing drawing;
  only<PhShaderRgbShiftNode>(drawing,
                             [](auto &node) { node.setShift({5.0f, 3.0f}); });
  show(drawing);
  const PhImage shifted = picture();
  EXPECT_COLOR(shifted.getPixel(32, 32), 0.0f, 1.0f, 0.0f);
  EXPECT_COLOR(shifted.getPixel(37, 29), 1.0f, 0.0f, 0.0f);
  EXPECT_COLOR(shifted.getPixel(27, 35), 0.0f, 0.0f, 1.0f);
}

// As dark as the picture is, taken together.
TEST_F(PhLayerShaderRender, HalftoneIsAsDarkAsWhatItPrints) {
  addPicture();
  for (const bool colored : {true, false})
    for (const float level : {0.0f, 0.4f, 0.6f, 0.8f, 1.0f}) {
      sprite->setTexture(PhRef<PhTextureResource>(
          flatTexture(PhColor(level, level, level, 1.0f))));
      LayerDrawing drawing;
      only<PhShaderHalftoneNode>(drawing, [&](auto &node) {
        node.setColored(colored);
        node.setAngle(0.0f);
      });
      show(drawing);
      const PhImage printed = picture();
      double sum = 0.0;
      for (int y = 0; y < kSize; ++y)
        for (int x = 0; x < kSize; ++x)
          sum += printed.getPixel(x, y).b;
      EXPECT_NEAR(sum / (kSize * kSize), level, 0.08)
          << level << (colored ? " in colour" : "");
      if (level == 0.0f || level == 1.0f) {
        EXPECT_NEAR(sum / (kSize * kSize), level, 0.02);
      }
    }
}

TEST_F(PhLayerShaderRender, VhsOfNoAmountIsThePicture) {
  addPicture();
  const auto worn = [&](float amount) {
    LayerDrawing drawing;
    only<PhShaderVhsNode>(drawing, [&](auto &node) { node.setAmount(amount); });
    show(drawing);
    return stored();
  };
  EXPECT_TRUE(worn(0.0f).size() > 0);
  const PhByteArray plain = worn(0.0f);
  EXPECT_TRUE(drawn->hasLiveContent()) << "a tape runs";
  drawn->setEnabled(false);
  EXPECT_LE(furthest(plain, stored(), false), 1);
  drawn->setEnabled(true);
  EXPECT_GT(furthest(plain, worn(1.0f), false), 5);
}

namespace {

// Of every brightness, in no order, but for a dark column on the left.
PhColor shuffled(int x, int y) {
  const float level = x < 8 ? 0.1f : 0.3f + 0.01f * ((x * 29 + y * 7) % 64);
  return {level, level, level, 1.0f};
}
double meanOf(const PhImage &picture) {
  double sum = 0.0;
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x)
      sum += picture.getPixel(x, y).g;
  return sum / (kSize * kSize);
}
PhColor aDot(int x, int y) {
  const float level = x == 32 && y == 32 ? 1.0f : 0.0f;
  return {level, level, level, 1.0f};
}

} // namespace

TEST_F(PhLayerShaderRender, PixelSortPutsEachRowInOrder) {
  addPicture();
  sprite->setTexture(PhRef<PhTextureResource>(textureOf(shuffled)));
  for (const bool reversed : {false, true}) {
    LayerDrawing drawing;
    only<PhShaderPixelSortNode>(drawing, [&](auto &node) {
      node.setThreshold(0.2f);
      node.setLength(64.0f);
      node.setReversed(reversed);
    });
    show(drawing);
    const PhImage sorted = picture();
    for (const int y : {0, 17, 63}) {
      EXPECT_NEAR(sorted.getPixel(3, y).r, 0.1f, 0.01f) << "too dark to go";
      // The same ones, and at most one place where a run begins.
      std::vector<int> before, after;
      int backwards = 0;
      for (int x = 0; x < kSize; ++x) {
        before.push_back(std::lround(shuffled(x, y).r * 255.0f));
        after.push_back(std::lround(sorted.getPixel(x, y).r * 255.0f));
        if (x > 8)
          backwards += reversed ? after[x] > after[x - 1] + 4
                                : after[x] < after[x - 1] - 4;
      }
      EXPECT_LE(backwards, 1);
      std::ranges::sort(before);
      std::ranges::sort(after);
      EXPECT_EQ(before, after);
    }
  }
}

TEST_F(PhLayerShaderRender, DirectionalAndRadialBlursGoTheirWay) {
  addPicture();
  sprite->setTexture(PhRef<PhTextureResource>(textureOf(aDot)));
  LayerDrawing along;
  only<PhShaderDirectionalBlurNode>(along, [](auto &node) {
    node.setRadius(8.0f);
    node.setAngle(90.0f);
  });
  show(along);
  PhImage blurred = picture();
  EXPECT_GT(blurred.getPixel(32, 28).r, 0.03f);
  EXPECT_GT(blurred.getPixel(32, 36).r, 0.03f);
  EXPECT_NEAR(blurred.getPixel(28, 32).r, 0.0f, 0.005f);

  for (const bool around : {false, true}) {
    LayerDrawing radial;
    only<PhShaderRadialBlurNode>(radial, [&](auto &node) {
      node.setCenter({0.0f, 0.5f});
      node.setAmount(0.4f);
      node.setAround(around);
    });
    show(radial);
    blurred = picture();
    // From the left the dot is drawn out sideways, or up and down.
    EXPECT_EQ(blurred.getPixel(36, 32).r > 0.02f, !around);
    EXPECT_EQ(blurred.getPixel(32, 28).r > 0.02f, around);
  }
}

TEST_F(PhLayerShaderRender, TiltShiftIsSharpInItsBand) {
  addPicture();
  sprite->setTexture(PhRef<PhTextureResource>(textureOf([](int x, int) {
    const float level = x / 2 % 2 ? 0.8f : 0.2f;
    return PhColor(level, level, level, 1.0f);
  })));
  LayerDrawing drawing;
  only<PhShaderTiltShiftNode>(drawing,
                              [](auto &node) { node.setRadius(8.0f); });
  show(drawing);
  const PhImage tilted = picture();
  EXPECT_NEAR(tilted.getPixel(32, 32).r, 0.2f, 0.01f);
  EXPECT_NEAR(tilted.getPixel(34, 32).r, 0.8f, 0.01f);
  EXPECT_NEAR(tilted.getPixel(32, 3).r, 0.5f, 0.08f);
  EXPECT_NEAR(tilted.getPixel(34, 60).r, 0.5f, 0.08f);
}

TEST_F(PhLayerShaderRender, PosterizeKeepsTheMeanWithItsDots) {
  addPicture();
  for (const float level : {0.1f, 0.4f, 0.75f}) {
    sprite->setTexture(PhRef<PhTextureResource>(
        flatTexture(PhColor(level, level, level, 1.0f))));
    LayerDrawing drawing;
    only<PhShaderPosterizeNode>(drawing, [](auto &node) {
      node.setLevels(2.0f);
      node.setDotSize(1.0f);
    });
    show(drawing);
    const PhImage dotted = picture();
    EXPECT_NEAR(meanOf(dotted), level, 0.035) << level;
    const float one = dotted.getPixel(5, 9).g;
    EXPECT_TRUE(one < 0.01f || one > 0.99f);
  }
}

TEST_F(PhLayerShaderRender, CrtAndFlowKeepAPlainPicture) {
  addPicture();
  sprite->setTexture(
      PhRef<PhTextureResource>(flatTexture(PhColor(0.4f, 0.4f, 0.4f, 1.0f))));
  LayerDrawing crt;
  only<PhShaderCrtNode>(crt, [](auto &node) { node.setLines(16.0f); });
  show(crt);
  const PhImage tube = picture();
  EXPECT_NEAR(meanOf(tube), 0.4, 0.06) << "as bright, but for its corners";
  EXPECT_NEAR(tube.getPixel(0, 0).g, 0.0f, 0.02f) << "beyond the glass";
  EXPECT_GT(spreadIn(tube, 16, 48), 0.15f) << "lines";
  for (const auto follow :
       {PhShaderFlowNode::Follow::Contours, PhShaderFlowNode::Follow::Noise}) {
    LayerDrawing flow;
    only<PhShaderFlowNode>(flow, [&](auto &node) { node.setFollow(follow); });
    show(flow);
    EXPECT_NEAR(center().g, 0.4f, 0.01f);
    EXPECT_FALSE(graph->program()->usesTime) << "it keeps still";
  }
}

// Along an edge there is nothing else to mix with, and it stays one.
TEST_F(PhLayerShaderRender, FlowGoesAlongTheEdges) {
  addPicture();
  sprite->setTexture(PhRef<PhTextureResource>(textureOf(noisyHalves)));
  LayerDrawing drawing;
  only<PhShaderFlowNode>(drawing, [](auto &node) {
    node.setReach(24.0f);
    node.setStrokeSize(12.0f);
  });
  show(drawing);
  const PhImage painted = picture();
  EXPECT_NEAR(painted.getPixel(29, 32).g, 0.25f, 0.08f);
  EXPECT_NEAR(painted.getPixel(34, 32).g, 0.75f, 0.08f);
}

TEST_F(PhLayerShaderRender, APictureMosaicIsMadeOfItself) {
  addPicture();
  sprite->setTexture(PhRef<PhTextureResource>(textureOf([](int x, int) {
    return x < kSize / 2 ? PhColor(0.0f, 0.0f, 0.0f, 1.0f)
                         : PhColor(1.0f, 1.0f, 1.0f, 1.0f);
  })));
  LayerDrawing drawing;
  only<PhShaderPictureMosaicNode>(drawing, [](auto &node) {
    node.setCount(4.0f);
    node.setTint(0.0f);
  });
  show(drawing);
  const PhImage small = picture();
  for (const int cell : {0, 1, 2, 3}) {
    EXPECT_NEAR(small.getPixel(cell * 16 + 3, 20).g, 0.0f, 0.05f);
    EXPECT_NEAR(small.getPixel(cell * 16 + 12, 20).g, 1.0f, 0.05f);
  }
}

TEST_F(PhLayerShaderRender, ATrailFadesByTimeAndNotByFrames) {
  addPicture();
  const auto white = flatTexture(PhColor(0.8f, 0.8f, 0.8f, 1.0f));
  const auto dark = flatTexture(PhColor(0.2f, 0.2f, 0.2f, 1.0f));
  double now = 0.0;
  for (const auto mode :
       {PhShaderTrailNode::Mode::Trail, PhShaderTrailNode::Mode::Smooth})
    for (const int rate : {30, 60}) {
      LayerDrawing drawing;
      auto *trail = drawing.add<PhShaderTrailNode>();
      trail->setMode(mode);
      trail->setHalfLife(0.5f);
      auto *sample = drawing.add<PhShaderSampleNode>();
      drawing.wire(trail, "picture", sample, "picture");
      drawing.wire(sample, "color", drawing.output, "color");
      show(drawing);
      drawn->reset();
      const auto pass = [&](int frames) {
        PhColor last;
        for (int i = 0; i < frames; ++i) {
          scene.advanceContent(now += 1.0 / rate);
          last = center();
        }
        return last;
      };
      sprite->setTexture(PhRef<PhTextureResource>(white));
      EXPECT_COLOR(pass(1), 0.8f, 0.8f, 0.8f); // there at once
      sprite->setTexture(PhRef<PhTextureResource>(dark));
      const PhColor half = pass(rate / 2);
      const bool fades = mode == PhShaderTrailNode::Mode::Trail;
      EXPECT_NEAR(half.r, fades ? 0.4f : 0.5f, 0.015f) << rate;
      pass(rate);
      EXPECT_NEAR(pass(rate).r, 0.2f, fades ? 0.005f : 0.03f);
    }
}

// Read twice, and made of another picture that is.
TEST(PhLayerShaderWriter, ATrailKeepsWhatItDraws) {
  LayerDrawing drawing;
  auto *blur = drawing.add<PhShaderGaussianBlurNode>();
  auto *trail = drawing.add<PhShaderTrailNode>();
  auto *again = drawing.add<PhShaderTrailNode>();
  auto *back = drawing.add<PhShaderFeedbackNode>();
  auto *sample = drawing.add<PhShaderSampleNode>();
  auto *earlier = drawing.add<PhShaderSampleNode>();
  auto *blend = drawing.add<PhShaderBlendNode>();
  drawing.wire(blur, "picture", trail, "picture");
  drawing.wire(trail, "picture", again, "picture");
  drawing.wire(trail, "picture", back, "picture");
  drawing.wire(again, "picture", sample, "picture");
  drawing.wire(back, "picture", earlier, "picture");
  drawing.wire(sample, "color", blend, "base");
  drawing.wire(earlier, "color", blend, "top");
  drawing.wire(blend, "color", drawing.output, "color");
  const auto source = written(drawing);
  ASSERT_TRUE(source.issues.empty()) << text(source.issues);
  EXPECT_EQ(
      std::ranges::count(source.program.passes, true, &PhShaderGraphPass::kept),
      2);
  EXPECT_EQ(source.program.passes.size(), 5u)
      << "a copy, two of the blur and the trails";
}

// ── What was a while ago ─────────────────────────────────────────────────────

namespace {

// A pass that is all of the grey "light" is set to.
PhShaderPassNode *lit(LayerDrawing &drawing) {
  auto *light = drawing.add<PhShaderFloatNode>();
  light->setParameter("light");
  auto *pass = drawing.add<PhShaderPassNode>();
  drawing.wire(light, "out", pass, "color");
  return pass;
}

void showOf(LayerDrawing &drawing, PhGraphNode *node) {
  auto *read = drawing.add<PhShaderSampleNode>();
  drawing.wire(node, "picture", read, "picture");
  drawing.wire(read, "color", drawing.output, "color");
  drawing.wire(read, "alpha", drawing.output, "opacity");
}

} // namespace

// One history does for all who read the same picture, and a pass at most is
// added for the layer's own.
TEST(PhLayerShaderWriter, DelaysOfOnePictureShareItsFrames) {
  LayerDrawing drawing;
  auto *early = drawing.add<PhShaderDelayNode>();
  early->setSeconds(0.1f);
  early->setRate(30.0f);
  auto *late = drawing.add<PhShaderDelayNode>();
  late->setSeconds(0.5f);
  late->setRate(20.0f);
  auto *small = drawing.add<PhShaderDelayNode>();
  small->setResolution(PhShaderResolution::Quarter);
  PhGraphNode *sum = nullptr;
  for (PhGraphNode *each : {early, late, small}) {
    auto *read = drawing.add<PhShaderSampleNode>();
    auto *add = drawing.add<PhShaderMathNode>();
    drawing.wire(each, "picture", read, "picture");
    drawing.wire(read, "color", add, "a");
    if (sum)
      drawing.wire(sum, "out", add, "b");
    sum = add;
  }
  drawing.wire(sum, "out", drawing.output, "color");
  const auto source = written(drawing);
  ASSERT_TRUE(source.issues.empty()) << text(source.issues);
  const auto &program = source.program;
  EXPECT_TRUE(program.usesTime);
  ASSERT_EQ(program.passes.size(), 4u);
  const auto copy = std::ranges::find_if(
      program.passes, [](const auto &pass) { return pass.reads.picture; });
  ASSERT_NE(copy, program.passes.end());
  EXPECT_TRUE(copy->kept);
  EXPECT_TRUE(copy->mipmaps) << "for the smaller one";
  ASSERT_EQ(program.histories.size(), 2u);
  const auto index = static_cast<size_t>(copy - program.passes.begin());
  const auto has = [&](const PhShaderGraphHistory &wanted) {
    return std::ranges::count(program.histories, wanted) == 1;
  };
  EXPECT_TRUE(has({.pass = index, .divisor = 1, .seconds = 0.5f, .frames = 15}))
      << "as far back and as dense as any of them asks";
  EXPECT_TRUE(
      has({.pass = index, .divisor = 4, .seconds = 1.0f, .frames = 60}));
}

TEST(PhLayerShaderWriter, KeepsNoMoreFramesThanThereMayBe) {
  LayerDrawing drawing;
  auto *delay = drawing.add<PhShaderDelayNode>();
  delay->setSeconds(1000.0f);
  delay->setRate(1000.0f);
  showOf(drawing, delay);
  auto source = written(drawing);
  ASSERT_EQ(source.program.histories.size(), 1u);
  EXPECT_EQ(source.program.histories[0].seconds, 60.0f);
  EXPECT_EQ(source.program.histories[0].frames,
            PhShaderGraphHistory::MaxFrames);
  // None at all is still the frame before.
  delay->setSeconds(0.0f);
  source = written(drawing);
  ASSERT_EQ(source.program.histories.size(), 1u);
  EXPECT_EQ(source.program.histories[0].frames, 1);
  EXPECT_GT(source.program.histories[0].seconds, 0.0f);
}

TEST(PhLayerShaderWriter, HasAnEndToItsHistories) {
  LayerDrawing drawing;
  PhGraphNode *before = drawing.add<PhShaderPassNode>();
  for (size_t i = 0; i <= PhShaderGraphProgram::MaxHistories; ++i) {
    auto *delay = drawing.add<PhShaderDelayNode>();
    drawing.wire(before, "picture", delay, "picture");
    before = delay;
  }
  showOf(drawing, before);
  const auto source = written(drawing);
  ASSERT_EQ(source.issues.size(), 1u) << text(source.issues);
  EXPECT_NE(source.issues[0].message.find("frames"), std::string::npos);
}

// By time, whatever the frame rate, and whether every frame is kept or some.
TEST_F(PhLayerShaderRender, ADelayIsAsLongAtAnyFrameRate) {
  LayerDrawing drawing;
  auto *delay = drawing.add<PhShaderDelayNode>();
  delay->setSeconds(0.5f);
  delay->setBlend(true);
  drawing.wire(lit(drawing), "picture", delay, "picture");
  showOf(drawing, delay);
  show(drawing);
  for (const int rate : {24, 50, 60, 144, 240}) {
    drawn->reset();
    // As the clock of a real show has them: never quite even.
    const auto moment = [&](int frame) {
      return static_cast<double>(frame) / rate + (frame % 3 - 1) * 0.0004;
    };
    for (int frame = 0; frame <= rate; ++frame) {
      const double now = moment(frame);
      drawn->setValue("light", PhVariant(0.1 + 0.8 * now));
      scene.advanceContent(10.0 + now);
      const PhColor seen = center();
      if (now < 0.49) {
        ASSERT_NEAR(seen.r, 0.0f, 0.003f) << rate << " at " << now;
      } else if (now > 0.52) {
        ASSERT_NEAR(seen.r, 0.1 + 0.8 * (now - 0.5), 0.008)
            << rate << " at " << now;
      }
    }
  }
}

// Not blended, what is shown is a frame there was.
TEST_F(PhLayerShaderRender, ADelayGivesWholeFrames) {
  LayerDrawing drawing;
  auto *delay = drawing.add<PhShaderDelayNode>();
  delay->setSeconds(0.1f);
  drawing.wire(lit(drawing), "picture", delay, "picture");
  showOf(drawing, delay);
  show(drawing);
  const auto level = [](int frame) { return (frame % 5) * 0.25f; };
  for (int frame = 0; frame < 40; ++frame) {
    drawn->setValue("light", PhVariant(static_cast<double>(level(frame))));
    scene.advanceContent(1.0 + frame / 60.0);
    const PhColor seen = center();
    if (frame >= 6)
      ASSERT_NEAR(seen.r, level(frame - 6), 0.003f) << frame;
    // A capture draws the moment once more.
    ASSERT_EQ(center().r, seen.r) << frame;
  }
  // A reset leaves none of them.
  drawn->reset();
  scene.advanceContent(9.0);
  EXPECT_COLOR(center(), 0.0f, 0.0f, 0.0f);
}

// Made of itself, it comes again and again, and fainter.
TEST_F(PhLayerShaderRender, ADelayMayGoInACircle) {
  LayerDrawing drawing;
  auto *light = drawing.add<PhShaderFloatNode>();
  light->setParameter("light");
  auto *pass = drawing.add<PhShaderPassNode>();
  auto *delay = drawing.add<PhShaderDelayNode>();
  delay->setSeconds(0.1f);
  auto *read = drawing.add<PhShaderSampleNode>();
  auto *fainter =
      calculated(drawing, PhShaderMathNode::Operation::Multiply, 0.5f);
  auto *more = calculated(drawing, PhShaderMathNode::Operation::Max);
  drawing.wire(pass, "picture", delay, "picture");
  drawing.wire(delay, "picture", read, "picture");
  drawing.wire(read, "color", fainter, "a");
  drawing.wire(fainter, "out", more, "a");
  drawing.wire(light, "out", more, "b");
  drawing.wire(more, "out", pass, "color");
  showOf(drawing, pass);
  show(drawing);
  for (int frame = 0; frame < 24; ++frame) {
    drawn->setValue("light", PhVariant(frame == 0 ? 0.8 : 0.0));
    scene.advanceContent(1.0 + frame / 60.0);
    const float expected =
        frame % 6 == 0 ? 0.8f * std::pow(0.5f, frame / 6) : 0.0f;
    ASSERT_NEAR(center().r, expected, 0.01f) << frame;
  }
}

// Each place late by its own time, told by another picture.
TEST_F(PhLayerShaderRender, ADelayMayDifferFromPlaceToPlace) {
  LayerDrawing drawing;
  auto *delay = drawing.add<PhShaderDelayNode>();
  delay->setLongest(0.5f);
  delay->setBlend(true);
  auto *map = drawing.add<PhShaderTextureNode>();
  map->setTexture("map");
  drawing.wire(lit(drawing), "picture", delay, "picture");
  drawing.wire(map, "color", delay, "seconds");
  showOf(drawing, delay);
  show(drawing);
  // A second on the right, of which there is only a half.
  drawn->setTexture("map", halves(PhColor(0.2f, 0.2f, 0.2f, 1.0f),
                                  PhColor(1.0f, 1.0f, 1.0f, 1.0f)));
  for (int frame = 0; frame <= 60; ++frame) {
    drawn->setValue("light", PhVariant(frame / 60.0));
    scene.advanceContent(1.0 + frame / 60.0);
    stored();
  }
  const PhImage seen = picture();
  EXPECT_NEAR(seen.getPixel(10, 32).r, 0.8f, 0.01f);
  EXPECT_NEAR(seen.getPixel(54, 32).r, 0.5f, 0.01f);
}

TEST_F(PhLayerShaderRender, ASlitScanIsLaterAlongTheWay) {
  using Pattern = PhShaderSlitScanNode::Pattern;
  const auto after = [&](const std::function<void(PhShaderSlitScanNode &)> &set,
                         int frames = 60) {
    LayerDrawing drawing;
    auto *scan = drawing.add<PhShaderSlitScanNode>();
    scan->setSeconds(0.8f);
    set(*scan);
    drawing.wire(lit(drawing), "picture", scan, "picture");
    showOf(drawing, scan);
    show(drawing);
    drawn->reset();
    for (int frame = 0; frame <= frames; ++frame) {
      drawn->setValue("light", PhVariant(frame / 60.0));
      scene.advanceContent(1.0 + frame / 60.0);
      stored();
    }
    return picture();
  };
  // Late by 0.8 s at its end; the pixels' middles are half a one in.
  const auto late = [](int pixel) {
    return 1.0f - 0.8f * (pixel + 0.5f) / kSize;
  };
  const PhImage down = after([](auto &) {});
  const PhImage right = after([](auto &scan) { scan.setAngle(0.0f); });
  const PhImage left = after([](auto &scan) {
    scan.setAngle(0.0f);
    scan.setReversed(true);
  });
  const PhImage out =
      after([](auto &scan) { scan.setPattern(Pattern::Circle); });
  for (const int at : {3, 20, 40, 63}) {
    EXPECT_NEAR(down.getPixel(5, at).r, late(at), 0.01f) << at;
    EXPECT_NEAR(down.getPixel(50, at).r, late(at), 0.01f) << at;
    EXPECT_NEAR(right.getPixel(at, 9).r, late(at), 0.01f) << at;
    EXPECT_NEAR(left.getPixel(at, 9).r, late(kSize - 1 - at), 0.01f) << at;
    const float x = (at + 0.5f) / kSize - 0.5f;
    EXPECT_NEAR(out.getPixel(at, at).r, 1.0f - 0.8f * std::abs(x) * 2.0f, 0.02f)
        << at;
  }
  // The first frame stands in for those before it.
  const PhImage young = after([](auto &) {}, 12);
  EXPECT_NEAR(young.getPixel(5, 2).r, 0.2f - 0.8f * 2.5f / kSize, 0.01f);
  EXPECT_NEAR(young.getPixel(5, 60).r, 0.0f, 0.01f);
}

// A bar that goes across the slit is a mark along the way, wherever it was.
TEST_F(PhLayerShaderRender, ASlitShowsOneLineOfThePicture) {
  addPicture();
  sprite->setTexture(PhRef<PhTextureResource>(halves(
      PhColor(1.0f, 0.0f, 0.0f, 1.0f), PhColor(0.0f, 0.0f, 1.0f, 1.0f))));
  LayerDrawing drawing;
  auto *scan = drawing.add<PhShaderSlitScanNode>();
  scan->setPattern(PhShaderSlitScanNode::Pattern::Slit);
  scan->setAngle(0.0f);
  scan->setCenter({0.25f, 0.5f});
  scan->setSeconds(0.2f);
  showOf(drawing, scan);
  show(drawing);
  const auto next = [&](int frame) {
    scene.advanceContent(1.0 + frame / 60.0);
    return picture();
  };
  PhImage seen;
  for (int frame = 0; frame < 20; ++frame)
    seen = next(frame);
  EXPECT_COLOR(seen.getPixel(60, 30), 1.0f, 0.0f, 0.0f);
  EXPECT_COLOR(seen.getPixel(3, 30), 1.0f, 0.0f, 0.0f);
  // Blue at the slit from now on: half of the way after half of the time.
  sprite->setTexture(PhRef<PhTextureResource>(halves(
      PhColor(0.0f, 0.0f, 1.0f, 1.0f), PhColor(1.0f, 0.0f, 0.0f, 1.0f))));
  for (int frame = 20; frame < 27; ++frame)
    seen = next(frame);
  EXPECT_COLOR(seen.getPixel(20, 30), 0.0f, 0.0f, 1.0f);
  EXPECT_COLOR(seen.getPixel(45, 30), 1.0f, 0.0f, 0.0f);
}

// A place stays the place it is, and what is see-through see-through.
TEST_F(PhLayerShaderRender, ADelayLeavesThePictureAsItIs) {
  addPicture();
  LayerDrawing plain;
  drawThroughAPass(plain);
  show(plain);
  const PhByteArray expected = stored();
  LayerDrawing drawing;
  auto *delay = drawing.add<PhShaderDelayNode>();
  delay->setSeconds(0.05f);
  showOf(drawing, delay);
  show(drawing);
  for (int frame = 0; frame < 8; ++frame) {
    scene.advanceContent(1.0 + frame / 60.0);
    stored();
  }
  EXPECT_LE(furthest(expected, stored(), false), 2);
}

// The array holds what it is said to, as small as it is said to be.
TEST_F(PhLayerShaderRender, AHistoryTakesOneTexture) {
  LayerDrawing drawing;
  auto *delay = drawing.add<PhShaderDelayNode>();
  delay->setSeconds(0.5f);
  delay->setRate(20.0f);
  delay->setResolution(PhShaderResolution::Half);
  auto *pass = lit(drawing);
  drawing.wire(pass, "picture", delay, "picture");
  showOf(drawing, delay);
  auto *device = PhEngine::instance().getSubsystem<PhGpuServer>().device();
  const auto formatOf = [&](bool wide) {
    show(drawing);
    PhGraphMaterial2d material(graph->program());
    material.size = {64.0f, 32.0f};
    material.frameTime = 0.05;
    material.pictureLinear = wide;
    PhGraphPasses passes;
    std::vector<float> rows;
    const auto render = [&](bool nextFrame) {
      auto cb = device->acquireCommandBuffer();
      EXPECT_TRUE(passes.render(*cb, material, {}, nextFrame));
      cb->submit(/*waitForIdle=*/true);
      rows.clear();
      passes.describeHistory(0, rows);
      EXPECT_EQ(rows.size(), PhShaderGraphHistory::Rows * 4);
      return static_cast<int>(rows[1]);
    };
    EXPECT_EQ(render(true), 0);
    const auto *frames = passes.history(0);
    // The pass that is kept has two, the delay's own is one, and the array.
    EXPECT_EQ(passes.textureCount(), 4u);
    EXPECT_EQ(frames->width(), 32u);
    EXPECT_EQ(frames->height(), 16u);
    EXPECT_EQ(frames->depthOrLayers(), 12u);
    EXPECT_EQ(render(true), 1);
    EXPECT_EQ(render(false), 1) << "the same frame again";
    EXPECT_EQ(render(true), 2);
    EXPECT_NEAR(rows[4], 0.05f, 1e-5f);
    EXPECT_NEAR(rows[5], 0.1f, 1e-5f);
    for (int i = 0; i < 20; ++i)
      render(true);
    EXPECT_EQ(rows[1], 12.0f);
    EXPECT_EQ(passes.history(0), frames);
    passes.forget();
    EXPECT_EQ(passes.history(0), nullptr);
    EXPECT_EQ(render(true), 0);
    return frames->format();
  };
  EXPECT_EQ(formatOf(false), PhGpuTextureFormat::RGBA8);
  EXPECT_EQ(formatOf(true), PhGpuTextureFormat::RGBA16F);
  pass->setContent(PhShaderPassNode::Content::Data);
  EXPECT_EQ(formatOf(false), PhGpuTextureFormat::RGBA32F);
}

// A project without the compiler has all of it on record.
TEST_F(PhLayerShaderRender, HistoriesAreKeptWithTheShader) {
  LayerDrawing drawing;
  auto *delay = drawing.add<PhShaderDelayNode>();
  delay->setSeconds(0.1f);
  drawing.wire(lit(drawing), "picture", delay, "picture");
  showOf(drawing, delay);
  show(drawing);
  const std::string file =
      PhFilePath::toUtf8(project.path / "Late.layershader");
  ASSERT_TRUE(graph->saveSource(file));
  auto &providers = PhEngine::instance().getSubsystem<PhProviderServer>();
  providers.remove("shaderGraph", "shadercross");
  auto again = std::make_shared<PhLayerShaderResource>();
  again->loadSource(file);
  again->setId(graph->id());
  again->load();
  EXPECT_TRUE(again->waitBuilt(30s));
  providers.add<PhShaderGraphCompiler>(
      std::make_shared<PhShaderCross>(bundle()));
  ASSERT_TRUE(again->program()) << again->status().message;
  EXPECT_EQ(again->status().severity, PhSeverity::Ok);
  EXPECT_EQ(again->program()->histories, graph->program()->histories);
  EXPECT_EQ(again->program()->reads, graph->program()->reads);
  ASSERT_EQ(again->program()->passes.size(), graph->program()->passes.size());
  for (size_t i = 0; i < again->program()->passes.size(); ++i)
    EXPECT_EQ(again->program()->passes[i].reads,
              graph->program()->passes[i].reads);
}

// ── A fluid ──────────────────────────────────────────────────────────────────

// From two cells in the height of a large picture down to its own grid, however
// fine that is, and within the passes a graph may have.
TEST(PhLayerShaderWriter, AFluidGoesFromCoarseToFine) {
  for (const auto resolution :
       {PhShaderResolution::Full, PhShaderResolution::Half,
        PhShaderResolution::Quarter, PhShaderResolution::Eighth}) {
    LayerDrawing drawing;
    auto *fluid = drawing.add<PhShaderFluidNode>();
    fluid->setResolution(resolution);
    auto *carry = drawing.add<PhShaderCarryNode>();
    drawing.wire(fluid, "flow", carry, "flow");
    showOf(drawing, carry);
    const auto source = written(drawing);
    ASSERT_TRUE(source.issues.empty()) << text(source.issues);
    const auto &passes = source.program.passes;
    EXPECT_LE(passes.size(), 20u);
    EXPECT_EQ(std::ranges::count(passes, true, &PhShaderGraphPass::kept), 3)
        << "the picture, the fluid and what it carries";
    std::vector<int> grids;
    for (const PhShaderGraphPass &pass : passes)
      if (pass.data)
        grids.push_back(pass.divisor);
    const int own = static_cast<int>(resolution);
    ASSERT_GT(grids.size(), 4u);
    EXPECT_EQ(grids[3], 1024) << "after the stir, the error and its sum";
    for (size_t i = 4; i + 1 < grids.size(); ++i)
      EXPECT_EQ(grids[i], grids[i - 1] / 2);
    EXPECT_EQ(grids[grids.size() - 2], own);
    EXPECT_EQ(grids.back(), own);
  }
}

namespace {

// White where `white` says so and see-through elsewhere, a texel for each of
// the canvas's.
std::shared_ptr<PhImageTextureResource>
drawnTexture(const std::function<bool(int x, int y)> &white,
             const PhColor &elsewhere = PhColor(0.0f, 0.0f, 0.0f, 0.0f)) {
  auto image = std::make_shared<PhImage>(kSize, kSize, PhPixelFormat::RGBA8);
  for (int y = 0; y < kSize; ++y)
    for (int x = 0; x < kSize; ++x)
      image->setPixel(
          x, y, white(x, y) ? PhColor(1.0f, 1.0f, 1.0f, 1.0f) : elsewhere);
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->pushImage(std::move(image));
  texture->update();
  return texture;
}

} // namespace

// Stirred with numbers, to the right by the layer's height a second. Between
// walls there is nowhere to go for all of it at once.
TEST_F(PhLayerShaderRender, AFluidTakesAPictureAlong) {
  addPicture();
  sprite->setTexture(PhRef<PhTextureResource>(
      drawnTexture([](int x, int) { return x < kSize / 2; },
                   PhColor(0.0f, 0.0f, 0.0f, 1.0f))));
  double now = 0.0;
  for (const bool walls : {false, true})
    for (const int rate : {30, 60}) {
      LayerDrawing drawing;
      auto *wind = drawing.add<PhShaderPassNode>();
      wind->setContent(PhShaderPassNode::Content::Data);
      wind->setColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
      auto *fluid = drawing.add<PhShaderFluidNode>();
      fluid->setWalls(walls);
      fluid->setSwirl(0.0f);
      auto *carry = drawing.add<PhShaderCarryNode>();
      carry->setHalfLife(1e4f);
      carry->setRenew(1e4f);
      drawing.wire(wind, "picture", fluid, "picture");
      drawing.wire(fluid, "flow", carry, "flow");
      showOf(drawing, carry);
      show(drawing);
      drawn->reset();
      PhImage last(kSize, kSize, PhImage::Format::RGBA8);
      for (int i = 0; i <= rate / 2; ++i) {
        scene.advanceContent(now += 1.0 / rate);
        last = picture();
      }
      for (const int y : {5, kSize / 2, kSize - 6}) {
        int white = 0;
        for (int x = 0; x < kSize; ++x)
          white += last.getPixel(x, y).r > 0.5f ? 1 : 0;
        // It takes a moment to go along.
        EXPECT_NEAR(white, walls ? kSize / 2 : kSize - 3, walls ? 1 : 3)
            << (walls ? "walls, " : "open, ") << rate << " a second, row " << y;
      }
    }
}

// A square that goes to the right pushes it that way behind itself, and it
// comes back above and below. One that stays leaves it alone.
TEST_F(PhLayerShaderRender, AFluidIsStirredByWhatMoves) {
  addPicture();
  LayerDrawing drawing;
  auto *fluid = drawing.add<PhShaderFluidNode>();
  auto *see = drawing.add<PhShaderSampleNode>();
  drawing.wire(fluid, "flow", see, "picture");
  drawing.wire(see, "color", drawing.output, "color");
  show(drawing);
  double now = 0.0;
  for (const int way : {1, 0, -1}) {
    drawn->reset();
    PhImage last(kSize, kSize, PhImage::Format::RGBA8);
    for (int i = 0; i < 20; ++i) {
      const int middle = kSize / 2 + way * (i - 19);
      sprite->setTexture(
          PhRef<PhTextureResource>(drawnTexture([&](int x, int y) {
            return std::abs(x - middle) < 8 && std::abs(y - kSize / 2) < 8;
          })));
      scene.advanceContent(now += 1.0 / 60.0);
      last = picture();
    }
    // Red is how fast it goes to the right; to the left shows as none.
    const float behind = last.getPixel(kSize / 2 - 10, kSize / 2).r;
    const float above = last.getPixel(kSize / 2, kSize / 2 - 18).r;
    if (way > 0) {
      EXPECT_GT(behind, 0.3f);
      EXPECT_LT(above, 0.02f);
    } else if (way < 0) {
      EXPECT_LT(behind, 0.02f);
      EXPECT_GT(above, 0.15f);
    } else {
      EXPECT_LT(behind, 0.02f);
      EXPECT_LT(above, 0.02f);
    }
  }
}

TEST_F(PhLayerShaderRender, AMoshKeepsThePictureAndMovesItAsTheNextOneDoes) {
  addPicture();
  const auto spots = [](int x, int y, int by) {
    const float level = 0.5f + 0.25f * std::sin((x - by) * 0.45f) +
                        0.25f * std::sin(y * 0.38f + (x - by) * 0.11f);
    return PhColor(level, level, level, 1.0f);
  };
  const auto sprites = [&](int by) {
    sprite->setTexture(PhRef<PhTextureResource>(
        textureOf([&](int x, int y) { return spots(x, y, by); })));
  };
  LayerDrawing drawing;
  auto *mosh = drawing.add<PhShaderDatamoshNode>();
  mosh->setRenew(1e6f);
  mosh->setBlock(PhShaderDatamoshNode::Block::Small);
  showOf(drawing, mosh);
  show(drawing);
  drawn->reset();
  double now = 0.0;
  const auto next = [&] {
    scene.advanceContent(now += 1.0 / 30.0);
    return picture();
  };
  // How far what is shown is from the spots, had they moved so far.
  const auto wrong = [&](const PhImage &image, int by) {
    double sum = 0.0;
    int count = 0;
    for (int y = 12; y < 52; ++y)
      for (int x = 20; x < 52; ++x, ++count)
        sum += std::abs(image.getPixel(x, y).g - spots(x, y, by).g);
    return sum / count;
  };
  sprites(0);
  EXPECT_LT(wrong(next(), 0), 0.01) << "there was none before it";
  EXPECT_LT(wrong(next(), 0), 0.01);
  // It goes along with what moves, though it never sees it again.
  PhImage image;
  for (int by = 1; by <= 8; ++by) {
    sprites(by);
    image = next();
  }
  EXPECT_LT(wrong(image, 8), 0.5 * wrong(image, 0));
  // Of something else that holds still, nothing is to be seen.
  sprite->setTexture(
      PhRef<PhTextureResource>(flatTexture(PhColor(1.0f, 0.0f, 0.0f, 1.0f))));
  const PhImage cut = next();
  EXPECT_LT(std::abs(cut.getPixel(32, 32).r - cut.getPixel(32, 32).g), 0.02f);
  // Until none is to be left as it was.
  mosh->setAmount(0.0f);
  show(drawing);
  next();
  EXPECT_COLOR(next().getPixel(32, 32), 1.0f, 0.0f, 0.0f);
}

// Without a flow it stays where it is, and fades by time and not by frames.
TEST_F(PhLayerShaderRender, WhatIsCarriedFades) {
  addPicture();
  const auto grey = flatTexture(PhColor(0.8f, 0.8f, 0.8f, 1.0f));
  const auto nothing = flatTexture(PhColor(0.0f, 0.0f, 0.0f, 0.0f));
  double now = 0.0;
  for (const int rate : {30, 60}) {
    LayerDrawing drawing;
    auto *carry = drawing.add<PhShaderCarryNode>();
    carry->setHalfLife(2.0f);
    showOf(drawing, carry);
    show(drawing);
    drawn->reset();
    sprite->setTexture(PhRef<PhTextureResource>(grey));
    scene.advanceContent(now += 1.0 / rate);
    EXPECT_COLOR(center(), 0.8f, 0.8f, 0.8f);
    sprite->setTexture(PhRef<PhTextureResource>(nothing));
    PhColor last;
    for (int i = 0; i < rate; ++i) {
      scene.advanceContent(now += 1.0 / rate);
      last = center();
    }
    EXPECT_NEAR(last.r, 0.8f * std::exp2(-0.5f), 0.02f) << rate;
  }
}

// ── Shaders in GLSL ──────────────────────────────────────────────────────────

namespace {

class PhGlslShaderRender : public PhLayerShaderRender {
protected:
  std::shared_ptr<PhGlslShaderResource> shader =
      std::make_shared<PhGlslShaderResource>();

  void write(const std::string &text) {
    shader->setText(text);
    ASSERT_TRUE(shader->waitBuilt(30s));
    ASSERT_TRUE(shader->issues().empty()) << ::text(shader->issues());
    ASSERT_TRUE(shader->program()) << shader->status().message;
    drawn->setGraph(PhRef<PhLayerShaderResource>(shader));
  }
};

} // namespace

// The picture as it is, read in each of the ways there are, on either canvas.
TEST_F(PhGlslShaderRender, ThePictureIsTheRightWayUp) {
  addPicture();
  const char *header =
      "/*{\"INPUTS\": [{\"NAME\": \"inputImage\", \"TYPE\": \"image\"}]}*/\n";
  for (const auto mode : {PhSceneColorMode::Sdr, PhSceneColorMode::Hdr}) {
    scene.setColorMode(mode);
    drawn->setEnabled(false);
    const PhByteArray expected = stored();
    drawn->setEnabled(true);
    for (const char *way :
         {"IMG_THIS_PIXEL(inputImage)",
          "IMG_PIXEL(inputImage, gl_FragCoord.xy)",
          "texture2D(inputImage, isf_FragNormCoord)",
          "texelFetch(inputImage, ivec2(gl_FragCoord.xy), 0)"}) {
      write(std::string(header) + "void main() { gl_FragColor = " + way +
            "; }");
      const bool half = mode == PhSceneColorMode::Hdr;
      const int most = furthest(expected, stored(), half);
      EXPECT_GE(most, 0);
      EXPECT_LE(most, half ? 8 : 1) << way;
    }
  }
}

// What is cropped away does not shine in at the edge.
TEST_F(PhGlslShaderRender, ACroppedPictureEndsAtItsEdge) {
  addPicture();
  auto image = std::make_shared<PhImage>(4, 1, PhPixelFormat::RGBA8);
  for (int x = 0; x < 4; ++x)
    image->setPixel(x, 0, PhColor(x < 2 ? 1.0f : 0.0f, 0.4f, 0.0f, 1.0f));
  auto halves = std::make_shared<PhImageTextureResource>();
  halves->setMinFilter(PhTextureFilter::Linear);
  halves->setMagFilter(PhTextureFilter::Linear);
  halves->pushImage(std::move(image));
  halves->update();
  sprite->setTexture(PhRef<PhTextureResource>(halves));
  sprite->setCropLeft(0.5f);
  write("/*{\"INPUTS\": [{\"NAME\": \"inputImage\", \"TYPE\": \"image\"}]}*/\n"
        "void main() { gl_FragColor = IMG_THIS_PIXEL(inputImage); }");
  const PhImage shown = picture();
  for (const int x : {0, 1, kSize / 2, kSize - 1})
    EXPECT_COLOR(shown.getPixel(x, kSize / 2), 0.0f, 0.4f, 0.0f);
}

TEST_F(PhGlslShaderRender, ItsPlacesBeginAtTheLowerLeft) {
  write("void mainImage(out vec4 c, in vec2 p) {\n"
        "  c = vec4(p / iResolution.xy, dFdy(p.y) * 0.5, 0.0);\n}");
  const PhImage image = picture();
  EXPECT_COLOR(image.getPixel(0, kSize - 1), 0.5f / kSize, 0.5f / kSize, 0.5f);
  EXPECT_COLOR(image.getPixel(kSize - 1, 0), 1.0f - 0.5f / kSize,
               1.0f - 0.5f / kSize, 0.5f);
}

TEST_F(PhGlslShaderRender, ALayerSetsWhatItNames) {
  write("/*{\"INPUTS\": ["
        "{\"NAME\": \"amount\", \"TYPE\": \"float\", \"DEFAULT\": 0.5},"
        "{\"NAME\": \"on\", \"TYPE\": \"bool\"},"
        "{\"NAME\": \"mode\", \"TYPE\": \"long\", \"VALUES\": [2, 4]},"
        "{\"NAME\": \"other\", \"TYPE\": \"image\"}]}*/\n"
        "void main() { gl_FragColor = vec4(amount, on ? 1.0 : 0.0, "
        "float(mode) / 4.0, 1.0) + IMG_THIS_PIXEL(other); }");
  // A picture that is not there is nothing.
  EXPECT_COLOR(center(), 0.5f, 0.0f, 0.5f);
  drawn->setValue("amount", PhVariant(0.25));
  drawn->setValue("on", PhVariant(true));
  drawn->setValue("mode", PhVariant(4.0));
  EXPECT_COLOR(center(), 0.25f, 1.0f, 1.0f);
  drawn->setTexture("other", flatTexture(PhColor(0.5f, 0.0f, 0.0f, 1.0f)));
  EXPECT_COLOR(center(), 0.75f, 1.0f, 1.0f);
}

// A dot that goes one to the right and one up in every frame, and a count.
TEST_F(PhGlslShaderRender, ABufferGoesOnFromFrameToFrame) {
  write("#tab Buffer A\n#iChannel0 \"self\"\n"
        "void mainImage(out vec4 c, in vec2 p) {\n"
        "  c = texelFetch(iChannel0, ivec2(p) - 1, 0);\n"
        "  if (iFrame == 0) c = vec4(ivec2(p) == ivec2(10, 20));\n"
        "  c.y = float(iFrame) * 0.1;\n}\n"
        "#tab Image\n#iChannel0 \"Buffer A\"\n"
        "void mainImage(out vec4 c, in vec2 p) {\n"
        "  c = texture(iChannel0, p / iResolution.xy);\n}\n");
  EXPECT_TRUE(drawn->hasLiveContent());
  double now = 0.0;
  for (int frame = 0; frame < 4; ++frame) {
    scene.advanceContent(now += 1.0 / 60.0);
    const PhImage image = picture();
    const int y = kSize - 1 - (20 + frame);
    const float count = 0.1f * static_cast<float>(frame);
    EXPECT_COLOR(image.getPixel(10 + frame, y), 1.0f, count, 1.0f);
    EXPECT_COLOR(image.getPixel(10 + frame, y - 1), 0.0f, count, 0.0f);
  }
  drawn->reset();
  scene.advanceContent(now += 1.0 / 60.0);
  EXPECT_COLOR(picture().getPixel(10, kSize - 1 - 20), 1.0f, 0.0f, 1.0f);
}

TEST_F(PhGlslShaderRender, APassIsAsLargeAsItSays) {
  write("/*{\"INPUTS\": [{\"NAME\": \"part\", \"TYPE\": \"float\", "
        "\"DEFAULT\": 0.5}], \"PASSES\": [{\"TARGET\": \"small\", "
        "\"WIDTH\": \"floor($WIDTH * $part)\", \"HEIGHT\": 16, "
        "\"FLOAT\": true}, {}]}*/\n"
        "void main() {\n"
        "  if (PASSINDEX == 0) gl_FragColor = vec4(RENDERSIZE, 0.0, 1.0);\n"
        "  else gl_FragColor = vec4(IMG_THIS_PIXEL(small).xy, "
        "IMG_SIZE(small).x, 64.0) / 64.0;\n}");
  EXPECT_COLOR(center(), 0.5f, 0.25f, 0.5f);
  drawn->setValue("part", PhVariant(0.75));
  EXPECT_COLOR(center(), 0.75f, 0.25f, 0.75f);
}

// With another program that has no compiler, what was compiled is what draws.
TEST_F(PhGlslShaderRender, ItIsKeptWithTheProject) {
  const std::string text =
      "/*{\"INPUTS\": [{\"NAME\": \"mode\", \"TYPE\": \"long\", "
      "\"VALUES\": [2, 4], \"LABELS\": [\"a\", \"b\"]}], "
      "\"PASSES\": [{\"TARGET\": \"t\", \"WIDTH\": \"$WIDTH/2\"}, {}]}*/\n"
      "void main() { gl_FragColor = PASSINDEX == 0 ? vec4(0.25 * float(mode)) "
      ": IMG_THIS_PIXEL(t); }";
  write(text);
  const auto before = shader->program();
  auto again = std::make_shared<PhGlslShaderResource>();
  again->setId(shader->id());
  auto &providers = PhEngine::instance().getSubsystem<PhProviderServer>();
  providers.remove("shaderGraph", "shadercross");
  again->setText(text);
  EXPECT_TRUE(again->waitBuilt(30s));
  providers.add<PhShaderGraphCompiler>(
      std::make_shared<PhShaderCross>(bundle()));
  const auto program = again->program();
  ASSERT_TRUE(program) << again->status().message;
  EXPECT_EQ(program->shaders(), before->shaders());
  EXPECT_TRUE(program->tellsFrame);
  EXPECT_EQ(program->passes[0].width, "WIDTH/2");
  ASSERT_EQ(program->values.size(), 1u);
  ASSERT_EQ(program->values[0].choices.size(), 2u);
  EXPECT_EQ(program->values[0].choices[1].name, "b");
}
