#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhMeshModify.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhProviderServer.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuTexture.hpp>
#include <render/PhCutoutShader.hpp>
#include <render/PhPostProcessChain.hpp>
#include <render/PhVertexOffset.hpp>
#include <resource/3d/PhGraphMaterial3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/graph/PhShaderGraphResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhAmbientOcclusionComponent3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshCopiesComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhProjectorComponent3d.hpp>
#include "PhShaderInputNodes.hpp"
#include "PhShaderLogicNodes.hpp"
#include "PhShaderMathNodes.hpp"
#include "PhShaderSceneTesting.hpp"
#include "PhShaderSurfaceNode.hpp"
#include "PhShaderTextureNodes.hpp"
#include "PhShaderVectorNodes.hpp"
#include "PhShaderViewNodes.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <memory>
#include <mutex>
#include <numeric>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// A graph that moves the vertices of the mesh it is on. What it draws is held
// against a mesh that was moved the same way before it was drawn: the picture,
// its shadows, and what lies on it all have to be of that shape.
namespace {

constexpr float kHeight = 0.35f;
constexpr float kWaves = 2.5f;

PhVector3f waved(const PhVector3f &p, float time = 0.0f) {
  return p + PhVector3f(0.0f, kHeight * std::sin(kWaves * p.x() + time), 0.0f);
}

// The same, as nodes: into `surface`'s offset, or as a height alone.
PhShaderNode *waves(Drawing &drawing, bool moving = false) {
  auto *place = drawing.add<PhShaderGeometryNode>();
  auto *split = drawing.add<PhShaderSplitNode>();
  auto *times = drawing.add<PhShaderMathNode>();
  times->setB(kWaves);
  auto *sine = drawing.add<PhShaderFunctionNode>();
  sine->setFunction(PhShaderFunctionNode::Function::Sine);
  auto *height = drawing.add<PhShaderMathNode>();
  height->setB(kHeight);
  drawing.wire(place, "position", split, "in");
  drawing.wire(split, "x", times, "a");
  if (moving) {
    auto *sum = drawing.add<PhShaderMathNode>();
    sum->setOperation(PhShaderMathNode::Operation::Add);
    drawing.wire(times, "out", sum, "a");
    drawing.wire(drawing.add<PhShaderTimeNode>(), "time", sum, "b");
    drawing.wire(sum, "out", sine, "in");
  } else {
    drawing.wire(times, "out", sine, "in");
  }
  drawing.wire(sine, "out", height, "a");
  return height;
}

PhShaderSurfaceNode *wavy(Drawing &drawing, bool moving = false) {
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setBaseColor(PhColor(0.7f, 0.4f, 0.2f, 1.0f));
  auto *up = drawing.add<PhShaderCombineNode>();
  drawing.wire(waves(drawing, moving), "out", up, "y");
  drawing.wire(up, "xyz", surface, "offset");
  return surface;
}

// Only what is to the left of x = 0 is there.
PhShaderCompareNode *halved(Drawing &drawing, PhShaderSurfaceNode *surface) {
  auto *split = drawing.add<PhShaderSplitNode>();
  auto *left = drawing.add<PhShaderCompareNode>();
  left->setComparison(PhShaderCompareNode::Comparison::Less);
  left->setB(0.0f);
  drawing.wire(drawing.add<PhShaderGeometryNode>(), "position", split, "in");
  drawing.wire(split, "x", left, "a");
  drawing.wire(left, "out", surface, "opacity");
  return left;
}

std::shared_ptr<PhMesh3d> sheet(float size = 3.0f, int levels = 6) {
  return PhMeshModify::subdivide(
      PhPrimitiveMesh3d::makePlaneGeometry(size, size), levels, false);
}

using PhShaderOffsetRender = PhShaderSceneTest;

} // namespace

// ── Writing it ───────────────────────────────────────────────────────────────

TEST(PhShaderOffset, ThereIsNoneWithoutOne) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  auto source = written(drawing);
  EXPECT_TRUE(source.offset.code.empty());
  EXPECT_EQ(source.code.find("PH_GRAPH_OFFSET"), std::string::npos);
  surface->setOffset({0.0f, 0.5f, 0.0f});
  surface->setMaxOffset(2.0f);
  source = written(drawing);
  EXPECT_FALSE(source.offset.code.empty());
  EXPECT_FLOAT_EQ(source.program.offset.reach, 2.0f);
}

// What the offset reads comes first, so that both shaders have it in the same
// places; what only the colours read is not in the vertex shader.
TEST(PhShaderOffset, ReadsItsOwnTexturesAndTime) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  auto *color = drawing.add<PhShaderTextureNode>();
  color->setTexture("color");
  auto *height = drawing.add<PhShaderTextureNode>();
  height->setTexture("height");
  drawing.wire(color, "color", surface, "baseColor");
  drawing.wire(drawing.add<PhShaderTimeNode>(), "sine", surface, "roughness");
  drawing.wire(height, "r", surface, "offset");
  auto source = written(drawing);
  ASSERT_TRUE(source.issues.empty()) << text(source.issues);
  ASSERT_EQ(source.program.textures.size(), 2u);
  EXPECT_EQ(source.program.textures[0].name, "height");
  EXPECT_EQ(source.program.offset.textures, 1u);
  EXPECT_TRUE(source.program.usesTime);
  EXPECT_FALSE(source.program.offset.usesTime);
  EXPECT_EQ(source.offset.code.find("phTexture1"), std::string::npos);
  EXPECT_EQ(source.code.find(".Sample(phSampler0"), std::string::npos);
}

TEST(PhShaderOffset, SaysWhatCannotGoIntoIt) {
  const auto told = [](auto *of, const char *output) {
    using Node = std::remove_pointer_t<decltype(of)>;
    Drawing drawing;
    auto *surface = drawing.add<PhShaderSurfaceNode>();
    auto *node = drawing.add<Node>();
    if constexpr (requires { node->setTexture("bumps"); })
      node->setTexture("bumps");
    drawing.wire(node, output, surface, "offset");
    const auto source = written(drawing);
    return source.issues.size() == 1 && source.issues[0].node == node->id() &&
           source.issues[0].message.starts_with("Not into the offset");
  };
  EXPECT_TRUE(told(static_cast<PhShaderCameraNode *>(nullptr), "position"));
  EXPECT_TRUE(told(static_cast<PhShaderFresnelNode *>(nullptr), "out"));
  EXPECT_TRUE(told(static_cast<PhShaderNormalMapNode *>(nullptr), "normal"));
  EXPECT_TRUE(told(static_cast<PhShaderPixelWidthNode *>(nullptr), "out"));
}

// ── Drawing with it ──────────────────────────────────────────────────────────

TEST_F(PhShaderOffsetRender, IsTheMeshMovedShadowsAndAll) {
  Drawing drawing;
  wavy(drawing);
  compile(drawing);
  expectAs(
      sheet(),
      PhMeshModify::move(sheet(), [](const PhVector3f &p) { return waved(p); }),
      "waves");
}

// Round, along the normal: the surface before it moves is not flat either.
TEST_F(PhShaderOffsetRender, GoesAlongTheNormal) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setBaseColor(PhColor(0.7f, 0.4f, 0.2f, 1.0f));
  auto *place = drawing.add<PhShaderGeometryNode>();
  auto *out = drawing.add<PhShaderMathNode>();
  drawing.wire(place, "normal", out, "a");
  drawing.wire(waves(drawing), "out", out, "b");
  drawing.wire(out, "out", surface, "offset");
  compile(drawing);
  const auto ball = PhPrimitiveMesh3d::makeSphereGeometry(0.7f, 128, 96);
  expectAs(ball,
           PhMeshModify::displace(ball,
                                  [](const PhMesh3d::Vertex &v) {
                                    return kHeight *
                                           std::sin(kWaves * v.position.x());
                                  }),
           "ball");
}

TEST_F(PhShaderOffsetRender, IsOccludedAsItMoved) {
  auto occlusion = std::make_shared<PhAmbientOcclusionComponent3d>();
  occlusion->setIntensity(2.0f);
  scene.rootNode()->addComponent(occlusion);
  scene.setAmbientLight(PhColor(0.9f, 0.9f, 0.9f, 1.0f));
  Drawing drawing;
  wavy(drawing);
  compile(drawing);
  expectAs(
      sheet(),
      PhMeshModify::move(sheet(), [](const PhVector3f &p) { return waved(p); }),
      "occluded", {0.0f, 0.25f, 0.0f});
}

TEST_F(PhShaderOffsetRender, MovesWithTheScenesTime) {
  Drawing drawing;
  wavy(drawing, /*moving=*/true);
  compile(drawing);
  EXPECT_TRUE(material->hasLiveTexture());
  auto *node = show(resource(sheet()), material);
  const uint64_t before = shadowOf(node);
  EXPECT_EQ(shadowOf(node), before);
  node->setActive(false);
  scene.advanceContent(1.0);
  EXPECT_NE(shadowOf(node), before) << "its shadow is not drawn again";
  expectAs(sheet(),
           PhMeshModify::move(
               sheet(), [](const PhVector3f &p) { return waved(p, 1.0f); }),
           "later");
}

TEST_F(PhShaderOffsetRender, ColoursThatReadTheClockLeaveTheShadowAlone) {
  Drawing drawing;
  auto *surface = wavy(drawing);
  drawing.wire(drawing.add<PhShaderTimeNode>(), "sine", surface, "roughness");
  compile(drawing);
  auto *node = show(resource(sheet()), material);
  const uint64_t before = shadowOf(node);
  scene.advanceContent(1.0);
  EXPECT_EQ(shadowOf(node), before);
}

// A picture as heights, and a value: both reach the vertices, and the shadow.
TEST_F(PhShaderOffsetRender, ReadsWhatTheMaterialSets) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setBaseColor(PhColor(0.7f, 0.4f, 0.2f, 1.0f));
  auto *height = drawing.add<PhShaderTextureNode>();
  height->setTexture("height");
  height->setContent(PhShaderTextureNode::Content::Data);
  auto *amount = drawing.add<PhShaderFloatNode>();
  amount->setParameter("amount");
  amount->setValue(0.0f);
  auto *times = drawing.add<PhShaderMathNode>();
  auto *up = drawing.add<PhShaderCombineNode>();
  drawing.wire(height, "r", times, "a");
  drawing.wire(amount, "out", times, "b");
  drawing.wire(times, "out", up, "y");
  drawing.wire(up, "xyz", surface, "offset");
  compile(drawing);

  // A smooth hill, as many texels as there are vertices; level at the edges,
  // where the outermost half of a texel is.
  constexpr int kTexels = 65;
  auto image =
      std::make_shared<PhImage>(kTexels, kTexels, PhPixelFormat::RGBA8);
  const auto hill = [](float u, float v) {
    const float height = std::sin(u * 3.14159f) * std::sin(v * 3.14159f);
    return height * height;
  };
  for (int y = 0; y < kTexels; ++y)
    for (int x = 0; x < kTexels; ++x)
      image->setPixel(x, y,
                      PhColor(hill((x + 0.5f) / kTexels, (y + 0.5f) / kTexels),
                              0.0f, 0.0f, 1.0f));
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->setImage(image);
  texture->prepareGpuResources();

  auto *node = show(resource(sheet()), material);
  uint64_t before = shadowOf(node);
  material->setTexture("height", texture);
  EXPECT_NE(shadowOf(node), before);
  before = shadowOf(node);
  material->setValue("amount", PhVariant(0.8));
  EXPECT_NE(shadowOf(node), before);
  node->setActive(false);
  expectAs(sheet(),
           PhMeshModify::displace(sheet(),
                                  [&](const PhMesh3d::Vertex &v) {
                                    return 0.8f *
                                           hill(v.texCoord.x(), v.texCoord.y());
                                  }),
           "hill", {0.0f, 0.1f, 0.0f});
}

// The three ways a mesh is drawn: by itself, several at once, and in copies.
TEST_F(PhShaderOffsetRender, ManyAreAsOneByOne) {
  Drawing drawing;
  wavy(drawing);
  compile(drawing);
  const auto mesh = resource(sheet(0.8f, 4));
  auto copies = std::make_shared<PhMeshCopiesComponent3d>();
  auto *node = add("Copies");
  node->transform().setPosition({0.0f, 0.6f, 0.0f});
  node->addComponent(copies);
  copies->setMesh(PhRef<PhMesh3dResource>(mesh));
  copies->setMaterials({material});
  copies->change(&PhMeshCopySettings::gridCount, PhVector3i(3, 1, 2),
                 "gridCount");
  copies->change(&PhMeshCopySettings::spacing, PhVector3f(1.0f, 1.0f, 1.0f),
                 "spacing");
  scene.advanceContent(0.01);
  const auto places = copies->readCopies();
  ASSERT_EQ(places.size(), 6u);
  const PhImage copied = picture();

  node->setActive(false);
  std::vector<PhNode3d *> each;
  for (const PhMeshCopy &place : places) {
    each.push_back(show(mesh, material));
    each.back()->transform().setPosition(
        {place.rows[3], place.rows[7], place.rows[11]});
  }
  const PhImage together = picture();
  EXPECT_EQ(between(copied, together, 2).far, 0);

  for (PhNode3d *one : each)
    one->getComponent<PhMeshRendererComponent3d>()->setMaterials({[&] {
      auto own = std::make_shared<PhGraphMaterial3dResource>();
      own->setGraph(PhRef<PhShaderGraphResource>(graph));
      return own;
    }()});
  EXPECT_EQ(between(picture(), together, 2).far, 0);
}

// Off the mesh as far as it may go, and no further, its shadow with it.
TEST_F(PhShaderOffsetRender, GoesNoFurtherThanItMay) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setBaseColor(PhColor(0.7f, 0.4f, 0.2f, 1.0f));
  surface->setOffset({0.0f, 50.0f, 0.0f});
  surface->setMaxOffset(0.75f);
  compile(drawing);
  EXPECT_FLOAT_EQ(material->vertexReach(), 0.75f);
  expectAs(sheet(1.5f, 2),
           PhMeshModify::move(sheet(1.5f, 2),
                              [](const PhVector3f &p) {
                                return p + PhVector3f(0.0f, 0.75f, 0.0f);
                              }),
           "raised", {0.0f, 0.2f, 0.0f});

  auto *node = show(resource(sheet(2.0f, 2)), material);
  node->transform().setPosition({20.0f, 0.0f, 0.0f});
  const PhAABB bounds = scene.computeWorldBounds();
  EXPECT_NEAR(bounds.max.x(), 21.75f, 1e-3f);
  EXPECT_NEAR(bounds.min.y(), -0.75f, 1e-3f);
}

// The same wire into the colour and into the offset is one value: what is made
// of where the surface is stays on it.
TEST_F(PhShaderOffsetRender, WhatItIsPaintedWithGoesAlong) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setShading(PhShaderSurfaceNode::Shading::Unlit);
  auto *place = drawing.add<PhShaderGeometryNode>();
  auto *split = drawing.add<PhShaderSplitNode>();
  drawing.wire(place, "position", split, "in");
  // As high as it was: the same all over, wherever it went.
  drawing.wire(split, "y", surface, "baseColor");
  auto *up = drawing.add<PhShaderCombineNode>();
  drawing.wire(waves(drawing), "out", up, "y");
  drawing.wire(up, "xyz", surface, "offset");
  compile(drawing);
  show(resource(sheet()), material)
      ->transform()
      .setPosition({0.0f, 0.5f, 0.0f});
  const PhImage drawn = picture();
  ASSERT_TRUE(drawn.isValid());
  const PhColor middle = drawn.getPixel(kSize / 2, kSize / 2);
  EXPECT_NEAR(middle.r, std::pow(0.5f, 1.0f / 2.2f), 0.01f);
  int same = 0;
  for (int x = kSize / 4; x < kSize * 3 / 4; ++x)
    same += std::abs(drawn.getPixel(x, kSize / 2).r - middle.r) < 0.01f;
  EXPECT_EQ(same, kSize / 2);
}

// A picture thrown on it falls on it where it is now.
TEST_F(PhShaderOffsetRender, AProjectorReachesIt) {
  auto *node = add("Projector");
  node->transform().setPosition({0.0f, 4.0f, 0.5f});
  node->transform().lookAt(PhVector3f::Zero());
  auto projector = std::make_shared<PhProjectorComponent3d>();
  projector->setShadingMode(PhProjectorComponent3d::ShadingMode::Decal);
  projector->setPerspective(40.0f, 0.1f, 100.0f);
  auto light = std::make_shared<PhImageTextureResource>();
  auto image = std::make_shared<PhImage>(8, 8, PhPixelFormat::RGBA8);
  for (int y = 0; y < 8; ++y)
    for (int x = 0; x < 8; ++x)
      image->setPixel(x, y,
                      (x + y) % 2 ? PhColor(0.0f, 1.0f, 0.0f, 1.0f)
                                  : PhColor(0.0f, 0.0f, 1.0f, 1.0f));
  light->setImage(image);
  light->prepareGpuResources();
  projector->setTexture(PhRef<PhTextureResource>(light));
  node->addComponent(projector);
  Drawing drawing;
  wavy(drawing);
  compile(drawing);
  expectAs(
      sheet(),
      PhMeshModify::move(sheet(), [](const PhVector3f &p) { return waved(p); }),
      "projected");
}

TEST_F(PhShaderOffsetRender, AnEditIsDrawnAndLetsTheOldOneGo) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setBaseColor(PhColor(0.7f, 0.4f, 0.2f, 1.0f));
  surface->setOffset({0.0f, 0.2f, 0.0f});
  compile(drawing);
  auto *node = show(resource(sheet(1.5f, 2)), material);
  const PhImage low = picture();
  const uint64_t before = shadowOf(node);
  surface->setOffset({0.0f, 0.9f, 0.0f});
  compile(drawing);
  PhEngine::instance().update(); // what lets the replaced shaders go
  EXPECT_NE(shadowOf(node), before);
  const PhImage high = picture();
  EXPECT_GT(between(low, high).far, 1000);
  // Back to none at all, and to the one before.
  surface->setOffset(PhVector3f::Zero());
  compile(drawing);
  PhEngine::instance().update();
  EXPECT_FALSE(material->vertexOffset(0.0));
  EXPECT_GT(between(picture(), high).far, 1000);
  surface->setOffset({0.0f, 0.2f, 0.0f});
  compile(drawing);
  PhEngine::instance().update();
  EXPECT_EQ(between(picture(), low, 0).far, 0);
}

// An exported project: the shaders, and nothing that makes them.
TEST_F(PhShaderOffsetRender, DrawsWhatWasCompiledWithoutTheCompiler) {
  Drawing drawing;
  halved(drawing, wavy(drawing, /*moving=*/true));
  compile(drawing);
  const std::string file =
      PhFilePath::toUtf8(project.path / "Waves.shadergraph");
  ASSERT_TRUE(graph->saveSource(file));
  material->setAlphaCutoff(0.5f);
  show(resource(sheet()), material);
  const PhImage made = picture();

  auto &providers = PhEngine::instance().getSubsystem<PhProviderServer>();
  providers.remove(PhShaderGraphCompiler::kKind, "shadercross");
  auto shipped = std::make_shared<PhShaderGraphResource>();
  shipped->loadSource(file);
  shipped->setId(graph->id()); // as the asset server names it afterwards
  shipped->load();
  EXPECT_TRUE(shipped->waitBuilt(30s));
  ASSERT_TRUE(shipped->program()) << shipped->status().message;
  EXPECT_EQ(shipped->program()->offset, graph->program()->offset);
  ASSERT_TRUE(shipped->program()->cutout);
  EXPECT_EQ(shipped->program()->cutout, graph->program()->cutout);
  material->setGraph(PhRef<PhShaderGraphResource>(shipped));
  EXPECT_EQ(between(made, picture(), 0).far, 0);
  providers.add<PhShaderGraphCompiler>(
      std::make_shared<PhShaderCross>(bundle()));

  // A vertex shader that is gone: there is nothing to draw with.
  const auto &shader = shipped->program()->offset.shader;
  for (const auto &entry :
       fs::directory_iterator(PhFilePath::resolve(shader).parent_path()))
    if (entry.path().filename().string().find("_placed") != std::string::npos)
      fs::remove(entry.path());
  providers.remove(PhShaderGraphCompiler::kKind, "shadercross");
  auto broken = std::make_shared<PhShaderGraphResource>();
  broken->loadSource(file);
  broken->setId(graph->id());
  broken->load();
  EXPECT_TRUE(broken->waitBuilt(30s));
  EXPECT_FALSE(broken->program());
  providers.add<PhShaderGraphCompiler>(
      std::make_shared<PhShaderCross>(bundle()));
}

// ── The holes in it ──────────────────────────────────────────────────────────

TEST(PhShaderCutout, IsOfWhatTheOpacityReadsAlone) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  EXPECT_TRUE(written(drawing).cutout.code.empty());
  auto *color = drawing.add<PhShaderTextureNode>();
  color->setTexture("color");
  auto *height = drawing.add<PhShaderTextureNode>();
  height->setTexture("height");
  auto *mask = drawing.add<PhShaderTextureNode>();
  mask->setTexture("mask");
  drawing.wire(color, "color", surface, "baseColor");
  drawing.wire(drawing.add<PhShaderTimeNode>(), "sine", surface, "roughness");
  drawing.wire(mask, "r", surface, "opacity");
  auto source = written(drawing);
  ASSERT_TRUE(source.issues.empty()) << text(source.issues);
  ASSERT_EQ(source.program.textures.size(), 2u);
  EXPECT_EQ(source.program.textures[0].name, "mask");
  EXPECT_EQ(source.program.cutout.textures, 1u);
  EXPECT_FALSE(source.program.cutout.usesTime);
  EXPECT_EQ(source.cutout.code.find("phTexture1"), std::string::npos);
  EXPECT_EQ(source.cutout.code.find("phShadePbr"), std::string::npos);

  // It is cut as it moved: what moves it comes first in all of them.
  drawing.wire(height, "r", surface, "offset");
  source = written(drawing);
  ASSERT_TRUE(source.issues.empty()) << text(source.issues);
  ASSERT_EQ(source.program.textures.size(), 3u);
  EXPECT_EQ(source.program.textures[0].name, "height");
  EXPECT_EQ(source.program.textures[1].name, "mask");
  EXPECT_EQ(source.program.offset.textures, 1u);
  EXPECT_EQ(source.program.cutout.textures, 2u);
  EXPECT_EQ(source.program.reads.textures, (std::vector<size_t>{0, 1, 2}));
}

TEST(PhShaderCutout, GoesByNothingALightDoesNotKnow) {
  const auto cut = [](auto *of, const char *output) {
    using Node = std::remove_pointer_t<decltype(of)>;
    Drawing drawing;
    auto *surface = drawing.add<PhShaderSurfaceNode>();
    drawing.wire(drawing.add<Node>(), output, surface, "opacity");
    const auto source = written(drawing);
    EXPECT_TRUE(source.issues.empty()) << text(source.issues);
    EXPECT_FALSE(source.code.empty());
    return !source.cutout.code.empty();
  };
  EXPECT_FALSE(cut(static_cast<PhShaderFresnelNode *>(nullptr), "out"));
  EXPECT_FALSE(cut(static_cast<PhShaderCameraNode *>(nullptr), "distance"));
  EXPECT_FALSE(cut(static_cast<PhShaderDepthFadeNode *>(nullptr), "fade"));
  EXPECT_FALSE(cut(static_cast<PhShaderScreenPositionNode *>(nullptr), "uv"));
  EXPECT_TRUE(cut(static_cast<PhShaderNoiseNode *>(nullptr), "out"));

  // The colours may, and the opacity need not.
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  drawing.wire(drawing.add<PhShaderScreenPositionNode>(), "uv", surface,
               "baseColor");
  drawing.wire(drawing.add<PhShaderNoiseNode>(), "out", surface, "opacity");
  const auto source = written(drawing);
  EXPECT_FALSE(source.cutout.code.empty());
  EXPECT_TRUE(source.program.tellsView);
}

TEST_F(PhShaderOffsetRender, ItsHolesAreInItsShadow) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  surface->setBaseColor(PhColor(0.7f, 0.4f, 0.2f, 1.0f));
  halved(drawing, surface);
  compile(drawing);
  material->setAlphaCutoff(0.5f);
  const auto half = PhMeshModify::move(
      PhPrimitiveMesh3d::makePlaneGeometry(1.5f, 3.0f),
      [](const PhVector3f &p) { return p - PhVector3f(0.75f, 0.0f, 0.0f); });
  expectAs(sheet(3.0f, 0), half, "half");
}

TEST_F(PhShaderOffsetRender, IsCutAsItMoved) {
  Drawing drawing;
  halved(drawing, wavy(drawing));
  compile(drawing);
  material->setAlphaCutoff(0.5f);
  const auto half = PhMeshModify::subdivide(
      PhPrimitiveMesh3d::makePlaneGeometry(1.5f, 3.0f), 6, false);
  expectAs(sheet(),
           PhMeshModify::move(half,
                              [](const PhVector3f &p) {
                                return waved(p - PhVector3f(0.75f, 0.0f, 0.0f));
                              }),
           "half of the waves");
}

// In copies, too, which are drawn by another vertex shader.
TEST_F(PhShaderOffsetRender, CopiesHaveTheHolesOfOne) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  halved(drawing, surface);
  compile(drawing);
  material->setAlphaCutoff(0.5f);
  const auto mesh = resource(sheet(0.8f, 0));
  auto copies = std::make_shared<PhMeshCopiesComponent3d>();
  auto *node = add("Copies");
  node->transform().setPosition({0.2f, 0.6f, 0.0f});
  node->addComponent(copies);
  copies->setMesh(PhRef<PhMesh3dResource>(mesh));
  copies->setMaterials({material});
  copies->change(&PhMeshCopySettings::gridCount, PhVector3i(3, 1, 2),
                 "gridCount");
  copies->change(&PhMeshCopySettings::spacing, PhVector3f(1.0f, 1.0f, 1.0f),
                 "spacing");
  scene.advanceContent(0.01);
  const auto places = copies->readCopies();
  ASSERT_EQ(places.size(), 6u);
  const PhImage copied = picture();
  node->setActive(false);
  EXPECT_GT(between(copied, picture()).far, 500);
  for (const PhMeshCopy &place : places)
    show(mesh, material)
        ->transform()
        .setPosition({place.rows[3], place.rows[7], place.rows[11]});
  EXPECT_EQ(between(copied, picture(), 2).far, 0);
}

// Of a view's masks, one that is seen through is in as many pictures as its
// opacity says.
TEST_F(PhShaderOffsetRender, ItsOpacityIsItsShareOfTheMasks) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  auto *amount = drawing.add<PhShaderFloatNode>();
  amount->setValue(0.25f);
  drawing.wire(amount, "out", surface, "opacity");
  compile(drawing);
  EXPECT_FALSE(material->shareShader(0.0, {})) << "nothing is seen through it";
  material->setTransparent(true);
  ASSERT_TRUE(material->shareShader(0.0, {}));
  auto *node = show(
      resource(PhPrimitiveMesh3d::makeBoxGeometry(1.0f, 1.0f, 1.0f)), material);

  constexpr uint32_t kSide = 64, kPictures = 16;
  auto &gpu = PhEngine::instance().getSubsystem<PhGpuServer>();
  const std::lock_guard lock(PhGpuServer::renderMutex());
  const auto target = [&](PhGpuTextureFormat format, PhGpuTextureUsage usage) {
    auto made = gpu.device()->newTexture();
    made->setFormat(format);
    made->setUsage(usage);
    made->setSize(kSide, kSide);
    return made->create() ? std::move(made) : nullptr;
  };
  const auto marks =
      target(PhGpuTextureFormat::R8,
             PhGpuTextureUsage::ColorTarget | PhGpuTextureUsage::Sampler);
  const auto depth =
      target(PhGpuTextureFormat::D32F, PhGpuTextureUsage::DepthStencilTarget);
  ASSERT_TRUE(marks && depth);
  // It is in the middle half of the picture, both ways.
  Eigen::Matrix4f flat = Eigen::Matrix4f::Identity();
  flat(2, 2) = 0.2f;
  flat(2, 3) = 0.5f;
  const auto counts = [&] {
    std::vector<int> seen(kSide * kSide);
    for (uint32_t picture = 0; picture < kPictures; ++picture) {
      auto commands = gpu.device()->acquireCommandBuffer();
      PhGpuColorTargetInfo color;
      color.texture = marks.get();
      color.clear = true;
      color.clearColor = PhColor(0.0f, 0.0f, 0.0f, 0.0f);
      PhGpuDepthStencilTargetInfo deep;
      deep.texture = depth.get();
      deep.clearDepthEnabled = true;
      if (!commands->beginRenderPass(&color, 1, &deep))
        return std::vector<int>();
      commands->setBlendConstant(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
      PhDepthRender3dContext context{*commands, PhMatrix4f(flat)};
      context.forView = true;
      context.width = context.height = kSide;
      context.mark = PhMark{picture, 3};
      node->getComponent<PhMeshRendererComponent3d>()->renderDepth3d(context);
      commands->endRenderPass();
      std::vector<uint8_t> bytes(kSide * kSide);
      if (!marks->download(*commands, bytes.data()))
        return std::vector<int>();
      for (size_t i = 0; i < seen.size(); ++i)
        seen[i] += bytes[i] == 255;
    }
    return seen;
  };
  // One side of it: as many of a power of two as there can be.
  material->setDoubleSided(false);
  const auto one = counts();
  EXPECT_EQ(std::ranges::count(one, 4), 32 * 32);
  EXPECT_EQ(std::ranges::count(one, 0), 64 * 64 - 32 * 32);
  // Both, of which the far one is seen through the near one.
  material->setDoubleSided(true);
  const auto both = counts();
  const double mean = std::accumulate(both.begin(), both.end(), 0.0) /
                      (32.0 * 32.0 * kPictures);
  EXPECT_NEAR(mean, 1.0 - 0.75 * 0.75, 0.02);
}

TEST_F(PhShaderOffsetRender, ItsShadowIsDrawnAgainWhenTheHolesChange) {
  Drawing drawing;
  auto *surface = drawing.add<PhShaderSurfaceNode>();
  auto *mask = drawing.add<PhShaderTextureNode>();
  mask->setTexture("mask");
  auto *amount = drawing.add<PhShaderFloatNode>();
  amount->setParameter("amount");
  amount->setValue(1.0f);
  auto *times = drawing.add<PhShaderMathNode>();
  drawing.wire(mask, "a", times, "a");
  drawing.wire(amount, "out", times, "b");
  drawing.wire(times, "out", surface, "opacity");
  drawing.wire(drawing.add<PhShaderTimeNode>(), "sine", surface, "roughness");
  compile(drawing);
  auto *node = show(resource(sheet(2.0f, 0)), material);
  EXPECT_FALSE(material->cutoutShader(0.0)) << "with no cutoff all of it is";
  const uint64_t whole = shadowOf(node);
  material->setAlphaCutoff(0.5f);
  ASSERT_TRUE(material->cutoutShader(0.0));
  uint64_t before = shadowOf(node);
  EXPECT_NE(before, whole);
  scene.advanceContent(1.0);
  EXPECT_EQ(shadowOf(node), before) << "only the colours read the clock";
  material->setValue("amount", PhVariant(0.8));
  EXPECT_NE(shadowOf(node), before);
  before = shadowOf(node);
  material->setAlphaCutoff(0.6f);
  EXPECT_NE(shadowOf(node), before);
  before = shadowOf(node);
  auto texture = std::make_shared<PhImageTextureResource>();
  auto image = std::make_shared<PhImage>(4, 4, PhPixelFormat::RGBA8);
  image->fill(PhColor(1.0f, 1.0f, 1.0f, 0.0f));
  texture->setImage(image);
  texture->prepareGpuResources();
  material->setTexture("mask", texture);
  EXPECT_NE(shadowOf(node), before);
  // None of it is left, nor of its shadow.
  const PhImage gone = picture();
  node->setActive(false);
  EXPECT_EQ(between(gone, picture(), 0).far, 0);
  // One that is seen through casts all of its shadow, as others do.
  material->setTransparent(true);
  EXPECT_FALSE(material->cutoutShader(0.0));

  Drawing moving;
  auto *left = halved(moving, moving.add<PhShaderSurfaceNode>());
  moving.wire(moving.add<PhShaderTimeNode>(), "time", left, "b");
  material->setTransparent(false);
  compile(moving);
  node->setActive(true);
  before = shadowOf(node);
  scene.advanceContent(0.5);
  EXPECT_NE(shadowOf(node), before);
}
