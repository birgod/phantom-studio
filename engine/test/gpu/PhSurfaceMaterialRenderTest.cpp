#include <PhEngine.hpp>
#include <codec/image/PhPictureCompression.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <math/PhHalf.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhLitMaterial3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhShaderMaterial3dResource.hpp>
#include <resource/3d/PhSurfaceMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <resource/texture/PhRenderTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhFogComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <cstring>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// The three built-in surface materials come out of one shader source built with
// different defines, and one C++ base that owns the pipeline cache. These
// render each of them and read the pixel back, so a variant that stops
// compiling, binds the wrong sampler slot, or loses its uniform layout fails
// here rather than silently drawing black in the viewport.
namespace {

constexpr PhColor kClearColor = PhColor(0.0f, 0.0f, 0.0f, 1.0f);

class PhSurfaceMaterialRender : public ::testing::Test {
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
  }
};

bool PhSurfaceMaterialRender::_engineReady = false;

// A plane lit head-on by one white light, viewed from above.
struct SurfaceSceneFixture {
  PhScene3d scene;
  std::shared_ptr<PhMesh3dResource> plane;
  PhMeshRendererComponent3d *renderer = nullptr;
  PhCameraComponent3d *camera = nullptr;

  SurfaceSceneFixture() {
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));

    plane = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makePlaneGeometry(10.0f, 10.0f));
    auto *planeNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Plane"));
    auto meshComp = std::make_shared<PhMeshComponent3d>();
    meshComp->setMesh(PhRef<PhMesh3dResource>(plane));
    planeNode->addComponent(std::move(meshComp));
    auto meshRenderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer = meshRenderer.get();
    planeNode->addComponent(std::move(meshRenderer));

    auto *lightNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Light"));
    lightNode->transform().setPosition({0.0f, 4.0f, 0.0f});
    lightNode->transform().lookAt(PhVector3f::Zero());
    auto light = std::make_shared<PhLightComponent3d>();
    light->setIntensity(2.0f);
    lightNode->addComponent(light);

    auto *cameraNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    auto eye = std::make_shared<PhCameraComponent3d>();
    camera = eye.get();
    cameraNode->addComponent(std::move(eye));
    cameraNode->transform().setPosition({0.0f, 6.0f, 0.01f});
    cameraNode->transform().lookAt(PhVector3f::Zero());
    camera->setResolution({512, 512});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera);
  }

  void use(std::shared_ptr<PhMaterial3dResource> material) {
    renderer->setMaterialAt(0, std::move(material));
  }
};

// The light, the surface normal and the camera are all on one axis, so the
// centre pixel sits exactly on the specular peak. That is the harshest place to
// sample: a smooth surface blows out to white there, correctly -- GGX at the
// mirror angle is ~200x the diffuse term, and Reinhard cannot bring that back.
// Tests reading a *colour* therefore keep the specular lobe out of the way
// (roughness up, or specular off); tests reading the *highlight* want it.
bool renderCenter(PhScene3d &scene, PhColor &out,
                  PhToneMapping toneMapping = PhToneMapping::ACES,
                  PhShadingMode mode = PhShadingMode::Full) {
  PhScene3dRenderer renderer;
  renderer.setSize(64, 64);
  renderer.setClearColor(kClearColor);
  renderer.setShadingMode(mode);
  renderer.postProcess().setToneMapping(toneMapping);
  if (!renderer.render(scene))
    return false;
  const PhImage *image = renderer.image();
  if (!image)
    return false;
  out = image->getPixel(32, 32);
  return true;
}

} // namespace

// ── Each variant draws ───────────────────────────────────────────────────────

// Unlit ignores lighting, and with tone mapping off it survives the round trip
// through the linear HDR target untouched: the material decodes its authored
// colour by 2.2 on the way in and the chain re-encodes by 2.2 on the way out.
// This is the contract that makes exact-colour work (video surfaces, swatches)
// possible.
TEST_F(PhSurfaceMaterialRender, UnlitPassesItsBaseColorThroughUngraded) {
  SurfaceSceneFixture fixture;
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColor(PhColor(0.25f, 0.5f, 0.75f, 1.0f));
  fixture.use(material);

  PhColor center;
  if (!renderCenter(fixture.scene, center, PhToneMapping::None))
    GTEST_SKIP() << "offscreen render unavailable";

  EXPECT_NEAR(center.r, 0.25f, 0.02f);
  EXPECT_NEAR(center.g, 0.5f, 0.02f);
  EXPECT_NEAR(center.b, 0.75f, 0.02f);
}

// With a tone curve selected, unlit is graded like everything else. "Unlit"
// means no lights reach it, not that it escapes the grade -- the same as Unity
// and Unreal. Somebody who needs the exact colour turns tone mapping off.
TEST_F(PhSurfaceMaterialRender, UnlitIsStillToneMapped) {
  SurfaceSceneFixture fixture;
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColor(PhColor(0.25f, 0.5f, 0.75f, 1.0f));
  fixture.use(material);

  PhColor graded;
  if (!renderCenter(fixture.scene, graded, PhToneMapping::ACES))
    GTEST_SKIP() << "offscreen render unavailable";

  // The grade moves it -- ACES lifts the mid tones -- while the ordering of
  // the channels survives.
  EXPECT_GT(graded.b, 0.75f);
  EXPECT_GT(graded.b, graded.g);
  EXPECT_GT(graded.g, graded.r);
}

TEST_F(PhSurfaceMaterialRender, LitRespondsToSceneLight) {
  SurfaceSceneFixture fixture;
  auto material = std::make_shared<PhLitMaterial3dResource>();
  material->setBaseColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  material->setSpecular(0.0f); // diffuse only, so the colour is readable
  fixture.use(material);

  PhColor center;
  if (!renderCenter(fixture.scene, center))
    GTEST_SKIP() << "offscreen render unavailable";

  EXPECT_GT(center.r, 0.4f);
  EXPECT_LT(center.b, 0.25f);
}

TEST_F(PhSurfaceMaterialRender, PbrRespondsToSceneLight) {
  SurfaceSceneFixture fixture;
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor(PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  material->setSpecularRoughness(
      1.0f); // spreads the lobe so diffuse carries the pixel
  fixture.use(material);

  PhColor center;
  if (!renderCenter(fixture.scene, center))
    GTEST_SKIP() << "offscreen render unavailable";

  EXPECT_GT(center.g, 0.3f);
  EXPECT_LT(center.r, 0.25f);
}

// A picture that glows is as it was authored, as one that is a colour is, and a
// map of linear light is that light.
TEST_F(PhSurfaceMaterialRender, AnEmissionMapIsDecodedAsAPictureIs) {
  const PhColor shown(0.25f, 0.5f, 0.75f, 1.0f);
  const auto light = [](float v) { return std::pow(v, 2.2f); };
  const PhColor linear(light(shown.r), light(shown.g), light(shown.b), 1.0f);
  const auto textureOf = [](const std::shared_ptr<PhImage> &image) {
    auto texture = std::make_shared<PhImageTextureResource>();
    texture->setImage(image);
    texture->prepareGpuResources();
    return PhRef<PhTextureResource>(texture);
  };
  auto drawn = std::make_shared<PhImage>(4, 4, PhPixelFormat::RGBA8);
  for (int i = 0; i < 16; ++i)
    drawn->setPixel(i % 4, i / 4, shown);
  auto lit = std::make_shared<PhImage>(4, 4, PhPixelFormat::RGBA16F);
  lit->setColorSpace({.transfer = PhColorTransfer::Linear});
  auto *halves = reinterpret_cast<uint16_t *>(lit->data());
  for (int i = 0; i < 16; ++i) {
    halves[i * 4] = phFloatToHalf(linear.r);
    halves[i * 4 + 1] = phFloatToHalf(linear.g);
    halves[i * 4 + 2] = phFloatToHalf(linear.b);
    halves[i * 4 + 3] = phFloatToHalf(1.0f);
  }
  const auto render = [](auto material, const PhColor &color,
                         const PhRef<PhTextureResource> &map,
                         PhShadingMode mode, PhColor &out) {
    material->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    material->setEmissionColor(color);
    material->setEmissionLuminance(1.0f);
    material->setEmissionColorMap(map);
    SurfaceSceneFixture fixture;
    fixture.use(material);
    return renderCenter(fixture.scene, out, PhToneMapping::None, mode);
  };
  const auto check = [&](auto make, PhShadingMode mode) {
    const PhColor white(1.0f, 1.0f, 1.0f, 1.0f);
    PhColor told, picture, map;
    if (!render(make(), linear, {}, mode, told))
      GTEST_SKIP() << "offscreen render unavailable";
    ASSERT_TRUE(render(make(), white, textureOf(drawn), mode, picture));
    ASSERT_TRUE(render(make(), white, textureOf(lit), mode, map));
    for (const PhColor &found : {told, picture, map}) {
      EXPECT_NEAR(found.r, shown.r, 0.02f);
      EXPECT_NEAR(found.g, shown.g, 0.02f);
      EXPECT_NEAR(found.b, shown.b, 0.02f);
    }
  };
  const auto pbr = [] {
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setSpecularWeight(0.0f);
    return material;
  };
  check(pbr, PhShadingMode::Full);
  check(pbr, PhShadingMode::Simple);
  check(
      [] {
        auto material = std::make_shared<PhLitMaterial3dResource>();
        material->setSpecular(0.0f);
        return material;
      },
      PhShadingMode::Full);
}

// A normal map in two channels, as an exported project has it, leans the
// surface as the one of three does, in both shaders.
TEST_F(PhSurfaceMaterialRender, ANormalMapInBlocksLeansTheSurfaceAsItDid) {
  auto leaning = std::make_shared<PhImage>(16, 16, PhPixelFormat::RGB8);
  leaning->fill(uint8_t{230}, uint8_t{100}, uint8_t{197});
  const std::shared_ptr<PhImage> blocks =
      phCompressPicture(leaning, PhPictureUse::Normal);
  ASSERT_NE(blocks, nullptr);
  ASSERT_EQ(blocks->format(), PhPixelFormat::BC5_RG);
  const auto render = [](auto material, const std::shared_ptr<PhImage> &map,
                         PhColor &out) {
    SurfaceSceneFixture fixture;
    // Dark enough for the tone mapping to leave the difference.
    material->setBaseColor(PhColor(0.4f, 0.4f, 0.4f, 1.0f));
    if (map) {
      auto texture = std::make_shared<PhImageTextureResource>();
      texture->setImage(map);
      material->setNormalMap(PhRef<PhTextureResource>(texture));
    }
    fixture.use(material);
    return renderCenter(fixture.scene, out);
  };
  const auto check = [&](auto make) {
    PhColor flat, wanted, found;
    if (!render(make(), nullptr, flat))
      GTEST_SKIP() << "offscreen render unavailable";
    ASSERT_TRUE(render(make(), leaning, wanted));
    ASSERT_TRUE(render(make(), blocks, found));
    EXPECT_LT(wanted.r, flat.r - 0.05f);
    EXPECT_NEAR(found.r, wanted.r, 0.02f);
  };
  check([] {
    auto material = std::make_shared<PhLitMaterial3dResource>();
    material->setSpecular(0.0f);
    return material;
  });
  check([] {
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setSpecularRoughness(1.0f);
    return material;
  });
}

// ── Lit ──────────────────────────────────────────────────────────────────────

// A light directly overhead reflects straight back into a camera directly
// overhead, so the highlight lands on the sampled pixel.
TEST_F(PhSurfaceMaterialRender, LitSpecularAddsHighlight) {
  PhColor matte;
  {
    SurfaceSceneFixture fixture;
    auto material = std::make_shared<PhLitMaterial3dResource>();
    material->setBaseColor(PhColor(0.1f, 0.1f, 0.1f, 1.0f));
    material->setSpecular(0.0f);
    fixture.use(material);
    if (!renderCenter(fixture.scene, matte))
      GTEST_SKIP() << "offscreen render unavailable";
  }

  PhColor glossy;
  {
    SurfaceSceneFixture fixture;
    auto material = std::make_shared<PhLitMaterial3dResource>();
    material->setBaseColor(PhColor(0.1f, 0.1f, 0.1f, 1.0f));
    material->setSpecular(1.0f);
    fixture.use(material);
    ASSERT_TRUE(renderCenter(fixture.scene, glossy));
  }

  EXPECT_GT(glossy.r, matte.r + 0.05f);
}

// ── PBR: the OpenPBR-leaning controls ────────────────────────────────────────

// Specular reflectance comes from the index of refraction, so raising it
// brightens the highlight on an otherwise black dielectric.
TEST_F(PhSurfaceMaterialRender, PbrSpecularIorDrivesReflectance) {
  auto sample = [&](float ior, PhColor &out) {
    SurfaceSceneFixture fixture;
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    material->setSpecularRoughness(0.15f);
    material->setSpecularIor(ior);
    fixture.use(material);
    return renderCenter(fixture.scene, out);
  };

  PhColor low;
  if (!sample(1.1f, low))
    GTEST_SKIP() << "offscreen render unavailable";
  PhColor high;
  ASSERT_TRUE(sample(2.4f, high));

  EXPECT_GT(high.r, low.r + 0.02f);
}

// specularWeight scales that same lobe, down to nothing.
TEST_F(PhSurfaceMaterialRender, PbrSpecularWeightScalesTheLobe) {
  auto sample = [&](float weight, PhColor &out) {
    SurfaceSceneFixture fixture;
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    material->setSpecularRoughness(0.15f);
    fixture.use(material);
    material->setSpecularWeight(weight);
    return renderCenter(fixture.scene, out);
  };

  PhColor off;
  if (!sample(0.0f, off))
    GTEST_SKIP() << "offscreen render unavailable";
  PhColor on;
  ASSERT_TRUE(sample(1.0f, on));

  EXPECT_LT(off.r, 0.02f);
  EXPECT_GT(on.r, off.r + 0.02f);
}

// The coat is a second lobe over everything else, so switching it on adds
// reflection to a surface whose own specular is disabled.
TEST_F(PhSurfaceMaterialRender, PbrCoatAddsASecondLobe) {
  auto sample = [&](float coat, PhColor &out) {
    SurfaceSceneFixture fixture;
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    material->setSpecularRoughness(1.0f);
    fixture.use(material);
    material->setSpecularWeight(0.0f);
    material->setCoatWeight(coat);
    material->setCoatRoughness(0.1f);
    return renderCenter(fixture.scene, out);
  };

  PhColor bare;
  if (!sample(0.0f, bare))
    GTEST_SKIP() << "offscreen render unavailable";
  PhColor coated;
  ASSERT_TRUE(sample(1.0f, coated));

  EXPECT_GT(coated.r, bare.r + 0.02f);
}

// Metal reflects its own base colour rather than a white dielectric highlight.
// Metal has no diffuse lobe at all, so the tint has to be read off the specular
// one -- rough enough that its peak does not simply clip to white.
TEST_F(PhSurfaceMaterialRender, PbrMetalTintsItsReflection) {
  SurfaceSceneFixture fixture;
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  material->setBaseColor(PhColor(1.0f, 0.2f, 0.0f, 1.0f));
  material->setBaseMetalness(1.0f);
  material->setSpecularRoughness(0.8f);
  fixture.use(material);

  PhColor center;
  if (!renderCenter(fixture.scene, center))
    GTEST_SKIP() << "offscreen render unavailable";

  EXPECT_GT(center.r, center.g + 0.1f);
  EXPECT_GT(center.g, center.b);
}

// ── Shared base ──────────────────────────────────────────────────────────────

// The opacity of what is not laid over anything says no more than where there
// is any of it: at the soft edge of a cutout, too, it is as bright and hides as
// much as in its middle.
TEST_F(PhSurfaceMaterialRender, WhatIsNotBlendedIsAllThereOrNotAtAll) {
  const auto unlit = std::make_shared<PhUnlitMaterial3dResource>();
  const auto lit = std::make_shared<PhLitMaterial3dResource>();
  const auto pbr = std::make_shared<PhPbrMaterial3dResource>();
  const auto within = std::make_shared<PhPbrMaterial3dResource>();
  pbr->setSpecularRoughness(1.0f);
  within->setSpecularRoughness(1.0f);
  within->setSubsurfaceWeight(0.5f);
  const auto check = [&](const auto &material, PhShadingMode mode) {
    SurfaceSceneFixture fixture;
    fixture.use(material);
    const auto drawn = [&](float opacity) {
      material->setBaseColor(PhColor(0.6f, 0.6f, 0.6f, opacity));
      PhColor out;
      EXPECT_TRUE(renderCenter(fixture.scene, out, PhToneMapping::None, mode));
      return out;
    };
    material->setAlphaCutoff(0.5f);
    const PhColor whole = drawn(1.0f), edge = drawn(0.6f);
    EXPECT_GT(whole.r, 0.2f);
    EXPECT_FLOAT_EQ(edge.a, 1.0f);
    EXPECT_NEAR(edge.r, whole.r, 0.005f);
    EXPECT_NEAR(drawn(0.4f).r, 0.0f, 0.005f);
    material->setAlphaCutoff(0.0f);
    const PhColor told = drawn(0.3f);
    EXPECT_FLOAT_EQ(told.a, 1.0f);
    EXPECT_NEAR(told.r, whole.r, 0.005f);
    // Blended, it still lets through what its opacity says.
    material->setTransparent(true);
    EXPECT_LT(drawn(0.3f).r, 0.8f * whole.r);
    material->setTransparent(false);
  };
  for (const auto mode : {PhShadingMode::Full, PhShadingMode::Simple}) {
    SCOPED_TRACE(static_cast<int>(mode));
    {
      SCOPED_TRACE("unlit");
      check(unlit, mode);
    }
    {
      SCOPED_TRACE("lit");
      check(lit, mode);
    }
    {
      SCOPED_TRACE("pbr");
      check(pbr, mode);
    }
    {
      SCOPED_TRACE("subsurface");
      check(within, mode);
    }
  }
}

// doubleSided and transparent moved up to PhSurfaceMaterial3dResource, so the
// unlit material gained both. Changing one has to rebuild the pipeline rather
// than keep drawing with the state it was first created with.
TEST_F(PhSurfaceMaterialRender, TransparentUnlitBlendsWithTheBackground) {
  SurfaceSceneFixture fixture;
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
  fixture.use(material);

  PhColor opaque;
  if (!renderCenter(fixture.scene, opaque, PhToneMapping::None))
    GTEST_SKIP() << "offscreen render unavailable";
  ASSERT_GT(opaque.r, 0.9f);

  material->setTransparent(true);
  material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 0.25f));
  PhColor blended;
  ASSERT_TRUE(renderCenter(fixture.scene, blended, PhToneMapping::None));

  // Blending now happens in the linear HDR target rather than in display
  // colour, which is the physically right place for it: a quarter alpha over
  // black is a quarter of the light, and 0.25 linear encodes to about 0.53.
  EXPECT_NEAR(blended.r, 0.53f, 0.04f);
}

namespace {

std::shared_ptr<PhUnlitMaterial3dResource> layer(PhColor color, int order) {
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColor(color);
  material->setTransparent(true);
  material->setRenderOrder(order);
  return material;
}

class DepthWritingUnlit : public PhUnlitMaterial3dResource {
protected:
  bool writesDepthWhenTransparent() const override { return true; }
};

} // namespace

// Two layers over one mesh (a face's iris and lashes), with no depth between
// them: the order says which is on top, not the slots.
TEST_F(PhSurfaceMaterialRender, TransparentLayersDrawInTheirRenderOrder) {
  SurfaceSceneFixture fixture;
  fixture.renderer->setMaterials({layer(PhColor(1.0f, 0.0f, 0.0f, 1.0f), 1),
                                  layer(PhColor(0.0f, 1.0f, 0.0f, 1.0f), 0)});
  PhColor center;
  if (!renderCenter(fixture.scene, center, PhToneMapping::None))
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_GT(center.r, 0.9f);
  EXPECT_LT(center.g, 0.1f);
}

// The same across meshes: a face's iris and lashes are each a node of their
// own, and the tree's order is not the one they draw in.
TEST_F(PhSurfaceMaterialRender, TransparentMeshesDrawInTheirRenderOrder) {
  SurfaceSceneFixture fixture;
  fixture.use(layer(PhColor(1.0f, 0.0f, 0.0f, 1.0f), 1));
  auto *over =
      fixture.scene.rootNode()->addChild(std::make_unique<PhNode3d>("Over"));
  auto mesh = std::make_shared<PhMeshComponent3d>();
  mesh->setMesh(PhRef<PhMesh3dResource>(fixture.plane));
  over->addComponent(std::move(mesh));
  auto renderer = std::make_shared<PhMeshRendererComponent3d>();
  renderer->setMaterialAt(0, layer(PhColor(0.0f, 1.0f, 0.0f, 1.0f), 0));
  over->addComponent(std::move(renderer));

  PhColor center;
  if (!renderCenter(fixture.scene, center, PhToneMapping::None))
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_GT(center.r, 0.9f);
  EXPECT_LT(center.g, 0.1f);
}

// Blended, yet writing depth: what comes after at the same depth is hidden.
TEST_F(PhSurfaceMaterialRender, ATransparentSurfaceMayWriteDepth) {
  SurfaceSceneFixture fixture;
  auto first = std::make_shared<DepthWritingUnlit>();
  first->setBaseColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  first->setTransparent(true);
  fixture.renderer->setMaterials(
      std::vector<std::shared_ptr<PhMaterial3dResource>>{
          first, layer(PhColor(0.0f, 1.0f, 0.0f, 1.0f), 0)});
  PhColor center;
  if (!renderCenter(fixture.scene, center, PhToneMapping::None))
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_GT(center.r, 0.9f);
  EXPECT_LT(center.g, 0.1f);
}

// One surface at the place of another: added, both show, and the first hides
// nothing by its depth, though it is of a kind that writes it.
TEST_F(PhSurfaceMaterialRender, AnAdditiveSurfaceHidesNothing) {
  SurfaceSceneFixture fixture;
  auto green = std::make_shared<DepthWritingUnlit>();
  green->setBaseColor(PhColor(0.0f, 0.6f, 0.0f, 1.0f));
  green->setAdditive(true);
  EXPECT_TRUE(green->isTransparent());
  fixture.use(green);
  auto red = std::make_shared<PhUnlitMaterial3dResource>();
  red->setBaseColor(PhColor(0.6f, 0.0f, 0.0f, 1.0f));
  red->setAdditive(true);
  red->setRenderOrder(1);
  auto *over =
      fixture.scene.rootNode()->addChild(std::make_unique<PhNode3d>("Over"));
  auto mesh = std::make_shared<PhMeshComponent3d>();
  mesh->setMesh(PhRef<PhMesh3dResource>(fixture.plane));
  over->addComponent(std::move(mesh));
  auto renderer = std::make_shared<PhMeshRendererComponent3d>();
  renderer->setMaterialAt(0, red);
  over->addComponent(std::move(renderer));

  PhColor center;
  if (!renderCenter(fixture.scene, center, PhToneMapping::None))
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_NEAR(center.r, 0.6f, 0.03f);
  EXPECT_NEAR(center.g, 0.6f, 0.03f);
  EXPECT_LT(center.b, 0.05f);
}

// What draws like the one before it takes over what that bound. Each is still
// as it is where nothing was drawn before it.
TEST_F(PhSurfaceMaterialRender, EachIsAsItIsAlone) {
  SurfaceSceneFixture fixture;
  fixture.scene.rootNode()->getChild(0)->setActive(false);
  auto fog = std::make_shared<PhFogComponent3d>();
  fixture.scene.rootNode()->createChild("Fog")->addComponent(fog);

  auto image = std::make_shared<PhImage>(2, 2, PhImage::Format::RGBA8);
  for (int i = 0; i < 4; ++i)
    image->setPixel(i % 2, i / 2,
                    i % 2 ? PhColor(1.0f, 0.3f, 0.1f, 1.0f)
                          : PhColor(0.1f, 0.4f, 1.0f, 0.2f));
  auto map = std::make_shared<PhImageTextureResource>();
  map->setImage(image);

  // Four by four, neighbours alike in most and not in all.
  std::vector<std::shared_ptr<PhSurfaceMaterial3dResource>> all;
  for (int i = 0; i < 16; ++i) {
    const PhColor color(0.2f + 0.05f * float(i), 0.9f - 0.05f * float(i), 0.4f,
                        0.6f);
    std::shared_ptr<PhSurfaceMaterial3dResource> made;
    if (i % 8 < 5) {
      auto pbr = std::make_shared<PhPbrMaterial3dResource>();
      pbr->setBaseColor(color);
      pbr->setSpecularRoughness(0.4f + 0.03f * float(i));
      if (i % 3 == 1)
        pbr->setBaseColorMap(PhRef<PhTextureResource>(map));
      made = pbr;
    } else if (i % 8 < 7) {
      auto lit = std::make_shared<PhLitMaterial3dResource>();
      lit->setBaseColor(color);
      made = lit;
    } else {
      auto unlit = std::make_shared<PhUnlitMaterial3dResource>();
      unlit->setBaseColor(color);
      made = unlit;
    }
    if (i == 3 || i == 4)
      made->setAlphaCutoff(0.3f);
    if (i == 4)
      made->setSmoothCutout(true);
    // Seen through, some in ways the fog goes by.
    made->setTransparent(i >= 8);
    made->setAdditive(i == 9);
    if (i == 10)
      made->setBlendMode(PhSurfaceMaterial3dResource::BlendMode::Multiply);
    if (i == 12)
      made->setTransparentFaces(
          PhSurfaceMaterial3dResource::TransparentFaces::BackThenFront);
    all.push_back(std::move(made));
  }
  auto tile = std::make_shared<PhMesh3dResource>(
      PhPrimitiveMesh3d::makePlaneGeometry(1.4f, 1.4f));
  std::vector<PhNode3d *> tiles;
  for (int i = 0; i < 16; ++i) {
    auto *node = fixture.scene.rootNode()->createChild("Tile");
    node->transform().setPosition(
        {1.5f * float(i % 4) - 2.25f, 0.0f, 1.5f * float(i / 4) - 2.25f});
    auto mesh = std::make_shared<PhMeshComponent3d>();
    mesh->setMesh(PhRef<PhMesh3dResource>(tile));
    node->addComponent(mesh);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, all[i]);
    node->addComponent(renderer);
    tiles.push_back(node);
  }

  const auto picture = [&] {
    PhScene3dRenderer renderer;
    renderer.setSize(64, 64);
    renderer.setClearColor(PhColor(0.3f, 0.3f, 0.3f, 1.0f));
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    std::vector<PhColor> pixels;
    if (renderer.render(fixture.scene) && renderer.image())
      for (int i = 0; i < 64 * 64; ++i)
        pixels.push_back(renderer.image()->getPixel(i % 64, i / 64));
    return pixels;
  };
  const auto together = picture();
  if (together.empty())
    GTEST_SKIP() << "offscreen render unavailable";
  for (PhNode3d *node : tiles)
    node->setActive(false);
  const auto none = picture();
  ASSERT_EQ(none.size(), together.size());
  // Each pixel is one tile's at most, but for the edges.
  std::vector<int> theirs(16, 0);
  for (int i = 0; i < 16; ++i) {
    tiles[i]->setActive(true);
    const auto alone = picture();
    ASSERT_EQ(alone.size(), together.size());
    for (size_t at = 0; at < alone.size(); ++at) {
      const PhColor &a = alone[at], &n = none[at], &t = together[at];
      if (std::abs(a.r - n.r) + std::abs(a.g - n.g) + std::abs(a.b - n.b) <
          0.02f)
        continue;
      ++theirs[i];
      ASSERT_NEAR(t.r, a.r, 0.01f) << i << " at " << at;
      ASSERT_NEAR(t.g, a.g, 0.01f) << i << " at " << at;
      ASSERT_NEAR(t.b, a.b, 0.01f) << i << " at " << at;
    }
    tiles[i]->setActive(false);
  }
  EXPECT_GT(std::ranges::count_if(theirs, [](int n) { return n > 40; }), 13);
}

// A live material draws in its slot's place, the saved one untouched, and
// set back to none the saved one draws again.
TEST_F(PhSurfaceMaterialRender, ALiveMaterialDrawsInTheSlotsPlace) {
  SurfaceSceneFixture fixture;
  auto saved = std::make_shared<PhUnlitMaterial3dResource>();
  saved->setBaseColor(PhColor(0.0f, 0.0f, 1.0f, 1.0f));
  fixture.use(saved);
  auto live = std::make_shared<PhUnlitMaterial3dResource>();
  live->setBaseColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  fixture.renderer->setLiveMaterialAt(0, live);

  PhColor center;
  if (!renderCenter(fixture.scene, center, PhToneMapping::None))
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_GT(center.r, 0.9f);
  EXPECT_LT(center.b, 0.1f);
  EXPECT_EQ(fixture.renderer->getMaterialAt(0), saved);

  fixture.renderer->setLiveMaterialAt(0, nullptr);
  EXPECT_EQ(fixture.renderer->getLiveMaterialAt(0), nullptr);
  ASSERT_TRUE(renderCenter(fixture.scene, center, PhToneMapping::None));
  EXPECT_GT(center.b, 0.9f);
}

// ── A user's own shader ──────────────────────────────────────────────────────

namespace {

// White wherever the mesh is: the depth pass's shaders stand in for a user's.
std::shared_ptr<PhShaderMaterial3dResource> whiteShader() {
  auto material = std::make_shared<PhShaderMaterial3dResource>();
  if (!material->loadShader("exe://shader/projector_depth.vert.spv",
                            "exe://shader/projector_depth.frag.spv", 0, 0))
    return nullptr;
  return material;
}

// A second plane at the first one's place, drawn with `material`.
void overlay(SurfaceSceneFixture &fixture,
             std::shared_ptr<PhMaterial3dResource> material) {
  auto *node =
      fixture.scene.rootNode()->addChild(std::make_unique<PhNode3d>("Over"));
  auto mesh = std::make_shared<PhMeshComponent3d>();
  mesh->setMesh(PhRef<PhMesh3dResource>(fixture.plane));
  node->addComponent(std::move(mesh));
  auto renderer = std::make_shared<PhMeshRendererComponent3d>();
  renderer->setMaterialAt(0, std::move(material));
  node->addComponent(std::move(renderer));
}

std::shared_ptr<PhUnlitMaterial3dResource> dimRed() {
  auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColor(PhColor(0.5f, 0.0f, 0.0f, 1.0f));
  return material;
}

} // namespace

// Added, its colour goes on top of what is there; over it, it replaces it.
// Both draw after the opaque surfaces, so neither is hidden by the plane
// under it at the same depth.
TEST_F(PhSurfaceMaterialRender, AShaderMaterialBlendsOrAdds) {
  PhColor over;
  PhColor added;
  for (auto mode : {PhShaderMaterial3dResource::BlendMode::Transparent,
                    PhShaderMaterial3dResource::BlendMode::Additive}) {
    SurfaceSceneFixture fixture;
    fixture.use(dimRed());
    auto white = whiteShader();
    if (!white)
      GTEST_SKIP() << "no GPU to make a pipeline on";
    white->setBlendMode(mode);
    white->setDepthWrite(false);
    // The same depth as the plane under it, which Less would hide.
    white->setDepthTest(false);
    EXPECT_TRUE(white->isTransparent());
    overlay(fixture, white);
    PhColor &out =
        mode == PhShaderMaterial3dResource::BlendMode::Additive ? added : over;
    // Reinhard leaves room above white, where ACES flattens it.
    if (!renderCenter(fixture.scene, out, PhToneMapping::Reinhard))
      GTEST_SKIP() << "offscreen render unavailable";
  }
  EXPECT_NEAR(over.r, over.g, 0.02f) << "white over red is white";
  EXPECT_GT(added.r, added.g + 0.02f) << "white added to red is redder";
  EXPECT_NEAR(added.g, over.g, 0.02f);
}

// Opaque, at the depth of the plane drawn before it: tested, hidden; not
// tested, drawn over it.
TEST_F(PhSurfaceMaterialRender, AShaderMaterialsDepthTestHidesItBehind) {
  for (bool test : {true, false}) {
    SurfaceSceneFixture fixture;
    // Two slots, so the red is not batched -- a batch draws at the end of the
    // opaque pass, after the white.
    fixture.renderer->setMaterials(
        std::vector<std::shared_ptr<PhMaterial3dResource>>{dimRed(), nullptr});
    auto white = whiteShader();
    if (!white)
      GTEST_SKIP() << "no GPU to make a pipeline on";
    white->setDepthTest(test);
    EXPECT_FALSE(white->isTransparent());
    overlay(fixture, white);
    PhColor center;
    if (!renderCenter(fixture.scene, center, PhToneMapping::None))
      GTEST_SKIP() << "offscreen render unavailable";
    if (test)
      EXPECT_LT(center.g, 0.1f) << "hidden behind the red at its depth";
    else
      EXPECT_GT(center.g, 0.9f) << "drawn over the red";
  }
}

// Culling one side draws the plane from one side only; which one depends on
// its winding, so the two answers just differ.
TEST_F(PhSurfaceMaterialRender, AShaderMaterialCullsTheFacesItSays) {
  float seen[3] = {};
  const PhShaderMaterial3dResource::CullMode modes[3] = {
      PhShaderMaterial3dResource::CullMode::None,
      PhShaderMaterial3dResource::CullMode::Back,
      PhShaderMaterial3dResource::CullMode::Front};
  for (int i = 0; i < 3; ++i) {
    SurfaceSceneFixture fixture;
    auto white = whiteShader();
    if (!white)
      GTEST_SKIP() << "no GPU to make a pipeline on";
    white->setCullMode(modes[i]);
    fixture.use(white);
    PhColor center;
    if (!renderCenter(fixture.scene, center, PhToneMapping::None))
      GTEST_SKIP() << "offscreen render unavailable";
    seen[i] = center.g;
  }
  EXPECT_GT(seen[0], 0.9f) << "both sides";
  EXPECT_GT(std::max(seen[1], seen[2]), 0.9f);
  EXPECT_LT(std::min(seen[1], seen[2]), 0.1f);
}

TEST_F(PhSurfaceMaterialRender, EveryVariantSharesOnePipelineCache) {
  SurfaceSceneFixture fixture;

  // Drawing all three in turn exercises three different fragment shaders
  // through the one cache; a key collision would draw the wrong one.
  auto unlit = std::make_shared<PhUnlitMaterial3dResource>();
  unlit->setBaseColor(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  fixture.use(unlit);
  PhColor unlitPixel;
  if (!renderCenter(fixture.scene, unlitPixel))
    GTEST_SKIP() << "offscreen render unavailable";

  auto lit = std::make_shared<PhLitMaterial3dResource>();
  lit->setBaseColor(PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  fixture.use(lit);
  PhColor litPixel;
  ASSERT_TRUE(renderCenter(fixture.scene, litPixel));

  auto pbr = std::make_shared<PhPbrMaterial3dResource>();
  pbr->setBaseColor(PhColor(0.0f, 0.0f, 1.0f, 1.0f));
  fixture.use(pbr);
  PhColor pbrPixel;
  ASSERT_TRUE(renderCenter(fixture.scene, pbrPixel));

  EXPECT_GT(unlitPixel.r, unlitPixel.g);
  EXPECT_GT(litPixel.g, litPixel.r);
  EXPECT_GT(pbrPixel.b, pbrPixel.r);
}

// Meshes of one shape are drawn as many at once as go into a draw: more than
// that are all there, each where it is, and so is the outline of each.
TEST_F(PhSurfaceMaterialRender, MeshesOfOneShapeAreDrawnWhereEachIs) {
  constexpr int kColumns = 10;
  constexpr int kRows = 7;
  PhScene3d scene;
  auto *cameraNode =
      scene.rootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
  auto camera = std::make_shared<PhCameraComponent3d>();
  cameraNode->addComponent(camera);
  cameraNode->transform().setPosition({0.0f, 0.0f, -10.0f});
  camera->setOrthographic(-5.0f, 5.0f, -5.0f, 5.0f, 0.1f, 100.0f);
  scene.setRuntimeCamera(camera.get());

  const auto material = std::make_shared<PhUnlitMaterial3dResource>();
  material->setBaseColor(PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  const PhMesh3dResource shape(
      PhPrimitiveMesh3d::makeBoxGeometry(0.4f, 0.4f, 0.4f));
  std::vector<PhNode3d *> boxes;
  for (int i = 0; i < kColumns * kRows; ++i) {
    auto *node = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Box"));
    node->transform().setPosition({static_cast<float>(i % kColumns) - 4.5f,
                                   static_cast<float>(i / kColumns) - 3.0f,
                                   0.0f});
    auto own = std::make_shared<PhMesh3dResource>();
    own->shareMeshFromOwner(shape);
    auto mesh = std::make_shared<PhMeshComponent3d>();
    mesh->setMesh(PhRef<PhMesh3dResource>(std::move(own)));
    node->addComponent(std::move(mesh));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, material);
    node->addComponent(std::move(renderer));
    boxes.push_back(node);
  }

  PhScene3dRenderer renderer;
  renderer.setSize(400, 400);
  renderer.setClearColor(kClearColor);
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  if (!renderer.render(scene) || !renderer.image())
    GTEST_SKIP() << "offscreen render unavailable";
  const auto pixelOf = [&](const PhNode3d &node, float right) {
    const PhVector3f at = node.transform().position();
    return renderer.image()->getPixel(
        static_cast<int>(200.0f + (at.x() + right) * 40.0f),
        static_cast<int>(200.0f - at.y() * 40.0f));
  };
  for (size_t i = 0; i < boxes.size(); ++i) {
    EXPECT_GT(pixelOf(*boxes[i], 0.0f).g, 0.9f) << "box " << i;
    EXPECT_LT(pixelOf(*boxes[i], 0.5f).g, 0.5f) << "beside box " << i;
  }

  ASSERT_TRUE(renderer.renderEditor(scene, *camera, boxes));
  for (size_t i = 0; i < boxes.size(); ++i)
    // Orange, around it.
    EXPECT_GT(pixelOf(*boxes[i], 0.23f).r, 0.8f) << "outline " << i;
}

// Meshes of one material are drawn one after another with what they share bound
// once: each is still where it is, turned as it is, and in its own colour, and
// what comes between them in the tree does not mix with them.
TEST_F(PhSurfaceMaterialRender, MeshesThatShareAMaterialAreEachThemselves) {
  PhScene3d scene;
  auto *cameraNode =
      scene.rootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
  auto camera = std::make_shared<PhCameraComponent3d>();
  cameraNode->addComponent(camera);
  cameraNode->transform().setPosition({0.0f, 0.0f, -10.0f});
  camera->setPerspective(60.0f, 0.1f, 100.0f);
  scene.setRuntimeCamera(camera.get());

  const auto colored = [](const PhColor &color) {
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(color);
    return material;
  };
  const auto red = colored(PhColor(1.0f, 0.0f, 0.0f, 1.0f));
  const auto green = colored(PhColor(0.0f, 1.0f, 0.0f, 1.0f));
  // Every one of its own geometry, so that none is an instance of another; the
  // last is mirrored, which takes a pipeline of its own.
  const auto add = [&](float x, std::shared_ptr<PhMaterial3dResource> material,
                       float scale = 1.0f) {
    auto *node = scene.rootNode()->addChild(std::make_unique<PhNode3d>("Box"));
    node->transform().setPosition({x, 0.0f, 0.0f});
    node->transform().setScale(PhVector3f(scale, 1.0f, 1.0f));
    auto mesh = std::make_shared<PhMeshComponent3d>();
    mesh->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makeBoxGeometry(1.0f, 1.0f, 1.0f))));
    node->addComponent(std::move(mesh));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, std::move(material));
    node->addComponent(std::move(renderer));
  };
  add(-4.0f, red);
  add(-2.0f, green);
  add(0.0f, red);
  add(2.0f, green);
  add(4.0f, red, -1.0f);

  PhScene3dRenderer renderer;
  renderer.setSize(240, 80);
  renderer.setClearColor(kClearColor);
  renderer.postProcess().setToneMapping(PhToneMapping::None);
  if (!renderer.render(scene) || !renderer.image())
    GTEST_SKIP() << "offscreen render unavailable";

  // From left to right, what each run of one colour is.
  std::string row;
  for (int x = 0; x < 240; ++x) {
    const PhColor at = renderer.image()->getPixel(x, 40);
    const char is = at.r > 0.8f && at.g < 0.1f   ? 'R'
                    : at.g > 0.8f && at.r < 0.1f ? 'G'
                    : at.r + at.g < 0.05f        ? '.'
                                                 : '?';
    if (is != '?' && (row.empty() || row.back() != is))
      row += is;
  }
  EXPECT_EQ(row, ".R.G.R.G.R.");
}

// Those that blend are drawn in the tree's order, whatever they share, and what
// they share is bound once for as many as follow each other: the picture is the
// one of as many materials that only look alike.
TEST_F(PhSurfaceMaterialRender, BlendedMeshesThatShareAMaterialAreLaidInOrder) {
  constexpr int kWidth = 240, kHeight = 80;
  // Which material each has, one over the other; 2 is both, on two slots.
  const auto drawn = [&](bool isShared) {
    PhScene3d scene;
    auto *cameraNode =
        scene.rootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    auto camera = std::make_shared<PhCameraComponent3d>();
    cameraNode->addComponent(camera);
    cameraNode->transform().setPosition({0.0f, 0.0f, -10.0f});
    camera->setPerspective(60.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera.get());

    const auto make = [](int which) {
      auto material = std::make_shared<PhUnlitMaterial3dResource>();
      material->setBaseColor(which ? PhColor(0.0f, 1.0f, 0.0f, 0.6f)
                                   : PhColor(1.0f, 0.0f, 0.0f, 0.4f));
      material->setTransparent(true);
      material->setDoubleSided(false);
      return material;
    };
    const std::shared_ptr<PhMaterial3dResource> both[] = {make(0), make(1)};
    const auto material = [&](int which) {
      return isShared ? both[which] : make(which);
    };
    int i = 0;
    for (const int which : {0, 0, 1, 1, 0, 2, 0, 1, 0, 0}) {
      auto *node =
          scene.rootNode()->addChild(std::make_unique<PhNode3d>("Box"));
      node->transform().setPosition({-4.5f + static_cast<float>(i),
                                     0.1f * static_cast<float>(i % 3),
                                     i % 2 ? 0.5f : -0.5f});
      // Some are mirrored, and turned inside out if that is not seen to.
      node->transform().setScale(
          PhVector3f(i % 4 == 1 ? -2.0f : 2.0f, 2.0f, 0.5f));
      auto mesh = std::make_shared<PhMeshComponent3d>();
      mesh->setMesh(PhRef<PhMesh3dResource>(std::make_shared<PhMesh3dResource>(
          PhPrimitiveMesh3d::makeBoxGeometry(1.0f, 1.0f, 1.0f))));
      node->addComponent(std::move(mesh));
      auto renderer = std::make_shared<PhMeshRendererComponent3d>();
      renderer->setMaterialAt(0, material(which % 2));
      if (which == 2)
        renderer->setMaterialAt(1, material(1));
      node->addComponent(std::move(renderer));
      ++i;
    }

    std::vector<PhColor> pixels;
    PhScene3dRenderer renderer;
    renderer.setSize(kWidth, kHeight);
    renderer.setClearColor(kClearColor);
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    if (renderer.render(scene) && renderer.image())
      for (int y = 0; y < kHeight; ++y)
        for (int x = 0; x < kWidth; ++x)
          pixels.push_back(renderer.image()->getPixel(x, y));
    return pixels;
  };
  const auto shared = drawn(true);
  if (shared.empty())
    GTEST_SKIP() << "offscreen render unavailable";
  const auto apart = drawn(false);
  ASSERT_EQ(shared.size(), apart.size());
  int differ = 0, seen = 0;
  for (size_t i = 0; i < shared.size(); ++i) {
    differ += shared[i].r != apart[i].r || shared[i].g != apart[i].g;
    seen += shared[i].r > 0.1f && shared[i].g > 0.1f;
  }
  EXPECT_EQ(differ, 0);
  EXPECT_GT(seen, 500) << "none lies over another";
}

namespace {

float linear(float shown) { return std::pow(shown, 2.2f); }

// Another of the fixture's planes, a little above it.
std::shared_ptr<PhMeshRendererComponent3d>
planeOver(SurfaceSceneFixture &fixture,
          std::shared_ptr<PhMaterial3dResource> material, float height = 0.1f) {
  auto *over =
      fixture.scene.rootNode()->addChild(std::make_unique<PhNode3d>("Over"));
  over->transform().setPosition({0.0f, height, 0.0f});
  auto mesh = std::make_shared<PhMeshComponent3d>();
  mesh->setMesh(PhRef<PhMesh3dResource>(fixture.plane));
  over->addComponent(std::move(mesh));
  auto renderer = std::make_shared<PhMeshRendererComponent3d>();
  renderer->setMaterialAt(0, std::move(material));
  over->addComponent(renderer);
  return renderer;
}

// Two sheets of one mesh, one above the other: the upper one faces up and is of
// `upper`, and is drawn first; the lower one faces down.
std::shared_ptr<PhMesh3dResource> twoSheets(const PhColor &upper,
                                            const PhColor &lower) {
  std::vector<PhMesh3d::Vertex> vertices;
  std::vector<uint32_t> indices;
  const auto sheet = [&](float y, const PhColor &color, bool up) {
    const auto first = static_cast<uint32_t>(vertices.size());
    for (const auto &[x, z] : {std::pair(-2.0f, -2.0f), std::pair(2.0f, -2.0f),
                               std::pair(2.0f, 2.0f), std::pair(-2.0f, 2.0f)})
      vertices.push_back(
          {{x, y, z}, {0.0f, up ? 1.0f : -1.0f, 0.0f}, color, {0.0f, 0.0f}});
    for (const uint32_t i : {0u, 2u, 1u, 0u, 3u, 2u})
      indices.push_back(first + i);
    if (!up)
      for (size_t i = indices.size() - 6; i < indices.size(); i += 3)
        std::swap(indices[i], indices[i + 1]);
  };
  sheet(1.0f, upper, true);
  sheet(0.5f, lower, false);
  auto mesh = std::make_shared<PhMesh3d>();
  const auto bytes = [](const auto &all) {
    return PhByteArray(reinterpret_cast<const uint8_t *>(all.data()),
                       all.size() * sizeof(all[0]));
  };
  mesh->setVertexData(bytes(vertices), static_cast<uint32_t>(vertices.size()));
  mesh->setIndexData(bytes(indices), static_cast<uint32_t>(indices.size()));
  return std::make_shared<PhMesh3dResource>(std::move(mesh));
}

} // namespace

// Tinted film and what lights up: by the light, not by what is shown of it.
TEST_F(PhSurfaceMaterialRender, MultipliesOrScreensWhatIsBehind) {
  using Blend = PhSurfaceMaterial3dResource::BlendMode;
  const PhColor behind(0.8f, 0.6f, 0.0f, 1.0f), over(0.5f, 1.0f, 0.4f, 1.0f);
  for (const Blend blend : {Blend::Multiply, Blend::Screen})
    for (const float opacity : {1.0f, 0.5f, 0.0f}) {
      SurfaceSceneFixture fixture;
      auto below = std::make_shared<PhUnlitMaterial3dResource>();
      below->setBaseColor(behind);
      fixture.use(below);
      auto film = std::make_shared<PhUnlitMaterial3dResource>();
      film->setBaseColor(PhColor(over.r, over.g, over.b, opacity));
      EXPECT_FALSE(film->isTransparent());
      film->setBlendMode(blend);
      EXPECT_TRUE(film->isTransparent());
      planeOver(fixture, film);
      PhColor center;
      if (!renderCenter(fixture.scene, center, PhToneMapping::None))
        GTEST_SKIP() << "offscreen render unavailable";
      const auto expected = [&](float a, float b) {
        a = linear(a);
        b = linear(b);
        return blend == Blend::Multiply
                   ? b * (1.0f + (a - 1.0f) * opacity)
                   : 1.0f - (1.0f - a * opacity) * (1.0f - b);
      };
      EXPECT_NEAR(linear(center.r), expected(over.r, behind.r), 0.015f);
      EXPECT_NEAR(linear(center.g), expected(over.g, behind.g), 0.015f);
      EXPECT_NEAR(linear(center.b), expected(over.b, behind.b), 0.015f);
    }
}

// A clear pane shows its highlight as a black one does, once that does not
// fade.
TEST_F(PhSurfaceMaterialRender, WhatIsMirroredNeedNotFade) {
  const auto shine = [](std::shared_ptr<PhMaterial3dResource> material) {
    SurfaceSceneFixture fixture;
    auto black = std::make_shared<PhUnlitMaterial3dResource>();
    black->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    fixture.use(black);
    planeOver(fixture, std::move(material));
    PhColor center;
    return renderCenter(fixture.scene, center, PhToneMapping::None)
               ? linear(center.g)
               : -1.0f;
  };
  const auto pbr = [](float opacity, bool fades, float coat = 0.0f) {
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(PhColor(0.9f, 0.9f, 0.9f, opacity));
    material->setSpecularRoughness(0.6f);
    material->setCoatWeight(coat);
    material->setCoatRoughness(0.5f);
    material->setTransparent(true);
    material->setOpacityAffectsSpecular(fades);
    return material;
  };
  const auto dark = [](float coat = 0.0f) {
    auto material = std::make_shared<PhPbrMaterial3dResource>();
    material->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    material->setSpecularRoughness(0.6f);
    material->setCoatWeight(coat);
    material->setCoatRoughness(0.5f);
    return material;
  };
  const float all = shine(dark());
  if (all < 0.0f)
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_GT(all, 0.02f);
  EXPECT_LT(all, 0.9f);
  EXPECT_NEAR(shine(pbr(0.0f, true)), 0.0f, 0.002f);
  EXPECT_NEAR(shine(pbr(0.0f, false)), all, 0.01f);
  EXPECT_NEAR(shine(pbr(0.0f, false, 1.0f)), shine(dark(1.0f)), 0.01f);
  // Of one that is opaque it makes no difference.
  EXPECT_NEAR(shine(pbr(1.0f, false)), shine(pbr(1.0f, true)), 0.005f);
  // Half way, what is below fades by half.
  const float whole = shine(pbr(1.0f, true));
  ASSERT_LT(whole, 0.98f);
  EXPECT_NEAR(shine(pbr(0.5f, false)), all + (whole - all) * 0.5f, 0.02f);

  auto lit = std::make_shared<PhLitMaterial3dResource>();
  lit->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 0.0f));
  lit->setSpecular(0.2f);
  lit->setTransparent(true);
  EXPECT_NEAR(shine(lit), 0.0f, 0.002f);
  lit->setOpacityAffectsSpecular(false);
  EXPECT_GT(shine(lit), 0.05f);
}

// A mesh that lies over itself: in the order of its triangles, only the
// nearest, or as it is right.
TEST_F(PhSurfaceMaterialRender, ATransparentMeshLiesOverItselfAsSaid) {
  using Faces = PhSurfaceMaterial3dResource::TransparentFaces;
  const auto look = [](Faces faces, bool doubleSided, bool mirrored = false,
                       PhShadingMode mode = PhShadingMode::Full) {
    SurfaceSceneFixture fixture;
    auto black = std::make_shared<PhUnlitMaterial3dResource>();
    black->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    fixture.use(black);
    auto material = std::make_shared<PhUnlitMaterial3dResource>();
    material->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 0.5f));
    material->setTransparent(true);
    material->setDoubleSided(doubleSided);
    material->setTransparentFaces(faces);
    auto *node =
        fixture.scene.rootNode()->addChild(std::make_unique<PhNode3d>("Two"));
    if (mirrored)
      node->transform().setScale(PhVector3f(-1.0f, 1.0f, 1.0f));
    auto mesh = std::make_shared<PhMeshComponent3d>();
    mesh->setMesh(PhRef<PhMesh3dResource>(twoSheets(
        PhColor(1.0f, 0.0f, 0.0f, 1.0f), PhColor(0.0f, 1.0f, 0.0f, 1.0f))));
    node->addComponent(std::move(mesh));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, material);
    node->addComponent(std::move(renderer));
    PhColor center;
    if (!renderCenter(fixture.scene, center, PhToneMapping::None, mode))
      return PhColor(-1.0f, 0.0f, 0.0f, 1.0f);
    return PhColor(linear(center.r), linear(center.g), 0.0f, 1.0f);
  };
  const PhColor asDrawn = look(Faces::All, true);
  if (asDrawn.r < 0.0f)
    GTEST_SKIP() << "offscreen render unavailable";
  // The near sheet first, and the far one over it.
  EXPECT_NEAR(asDrawn.r, 0.25f, 0.01f);
  EXPECT_NEAR(asDrawn.g, 0.5f, 0.01f);
  for (const bool mirrored : {false, true}) {
    const PhColor right = look(Faces::BackThenFront, true, mirrored);
    EXPECT_NEAR(right.r, 0.5f, 0.01f) << mirrored;
    EXPECT_NEAR(right.g, 0.25f, 0.01f) << mirrored;
    const PhColor nearest = look(Faces::Nearest, true, mirrored);
    EXPECT_NEAR(nearest.r, 0.5f, 0.01f) << mirrored;
    EXPECT_NEAR(nearest.g, 0.0f, 0.01f) << mirrored;
    // One sided, it has no far side.
    const PhColor side = look(Faces::BackThenFront, false, mirrored);
    EXPECT_NEAR(side.r, 0.5f, 0.01f) << mirrored;
    EXPECT_NEAR(side.g, 0.0f, 0.01f) << mirrored;
  }
}

// Meshes that share it are each drawn so, and those drawn after are none the
// wiser.
TEST_F(PhSurfaceMaterialRender, MeshesDrawnTwiceLeaveTheNextAsItIs) {
  using Faces = PhSurfaceMaterial3dResource::TransparentFaces;
  const auto look = [](Faces faces) {
    SurfaceSceneFixture fixture;
    auto black = std::make_shared<PhUnlitMaterial3dResource>();
    black->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    fixture.use(black);
    auto shared = std::make_shared<PhUnlitMaterial3dResource>();
    shared->setBaseColor(PhColor(1.0f, 0.0f, 0.0f, 0.5f));
    shared->setTransparent(true);
    shared->setTransparentFaces(faces);
    auto last = std::make_shared<PhUnlitMaterial3dResource>();
    last->setBaseColor(PhColor(0.0f, 1.0f, 0.0f, 0.5f));
    last->setTransparent(true);
    last->setRenderOrder(1);
    planeOver(fixture, shared, 0.1f);
    planeOver(fixture, shared, 0.2f);
    planeOver(fixture, last, 0.3f);
    PhColor center;
    renderCenter(fixture.scene, center, PhToneMapping::None);
    return PhColor(linear(center.r), linear(center.g), 0.0f, 1.0f);
  };
  const PhColor plain = look(Faces::All);
  if (plain.g < 0.1f)
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_NEAR(plain.r, 0.375f, 0.01f);
  EXPECT_NEAR(plain.g, 0.5f, 0.01f);
  for (const Faces faces : {Faces::Nearest, Faces::BackThenFront}) {
    const PhColor twice = look(faces);
    EXPECT_NEAR(twice.r, plain.r, 0.01f);
    EXPECT_NEAR(twice.g, plain.g, 0.01f);
  }
}

// The edge of a cutout that goes across the pixels at a slant: with
// multisampling it has steps in between, as many as that of a mesh, and is
// where it was.
TEST_F(PhSurfaceMaterialRender, ACutoutHasEdgesAsSmoothAsAMesh) {
  constexpr int kSide = 128;
  const auto draw = [](bool smooth, PhCameraComponent3d::AntiAliasing samples) {
    SurfaceSceneFixture fixture;
    auto image = std::make_shared<PhImage>(64, 64, PhPixelFormat::RGBA8);
    // Steep enough that the opacity changes by many of its 256 steps from one
    // pixel to the next: a GPU may filter such a texture in those steps, and
    // where in the pixel the edge is cannot be told from one of them.
    for (int y = 0; y < 64; ++y)
      for (int x = 0; x < 64; ++x) {
        const float past =
            static_cast<float>(x) + 0.25f * static_cast<float>(y) - 40.0f;
        image->setPixel(x, y,
                        PhColor(1.0f, 1.0f, 1.0f,
                                std::clamp(0.5f + past / 8.0f, 0.0f, 1.0f)));
      }
    auto texture = std::make_shared<PhImageTextureResource>();
    texture->setImage(image);
    texture->prepareGpuResources();
    auto leaf = std::make_shared<PhUnlitMaterial3dResource>();
    leaf->setBaseColorMap(PhRef<PhTextureResource>(texture));
    leaf->setAlphaCutoff(0.5f);
    leaf->setSmoothCutout(smooth);
    fixture.use(leaf);
    auto target = std::make_shared<PhRenderTextureResource>();
    target->setSize(kSide, kSide);
    target->setClearColor(kClearColor);
    auto *camera = fixture.camera;
    camera->setTargetTexture(PhRef<PhRenderTextureResource>(target));
    camera->setAntiAliasing(samples);
    fixture.scene.load();
    PhColor unused;
    std::vector<float> seen;
    if (!renderCenter(fixture.scene, unused))
      return seen;
    const auto drawn = target->acquireImage();
    if (drawn && drawn->isValid())
      for (int y = 0; y < kSide; ++y)
        for (int x = 0; x < kSide; ++x)
          seen.push_back(drawn->getPixel(x, y).g);
    return seen;
  };
  using Samples = PhCameraComponent3d::AntiAliasing;
  const auto between = [](const std::vector<float> &seen) {
    const float white = std::ranges::max(seen);
    return std::ranges::count_if(
        seen, [&](float g) { return g > 0.05f * white && g < 0.95f * white; });
  };
  const auto covered = [](const std::vector<float> &seen) {
    return std::ranges::count_if(seen, [](float g) { return g > 0.4f; });
  };
  const auto hard = draw(false, Samples::MSAA4x);
  if (hard.empty())
    GTEST_SKIP() << "offscreen render unavailable";
  EXPECT_GT(covered(hard), kSide * kSide / 4);
  EXPECT_LT(covered(hard), kSide * kSide * 3 / 4);
  EXPECT_LE(between(hard), 2);
  const auto smooth = draw(true, Samples::MSAA4x);
  // The edge moves by a quarter of a pixel a row, so of every four rows two or
  // three have a step (one of three samples in four counts as white).
  EXPECT_GT(between(smooth), kSide / 3);
  EXPECT_NEAR(covered(smooth), covered(hard), kSide);
  // It is as bright up to its edge, and nothing shows through it there. Either
  // end of a row is well inside it.
  for (const auto &seen : {hard, smooth}) {
    const size_t row = size_t(kSide) * kSide / 2;
    EXPECT_LE(std::ranges::max(seen),
              std::max(seen[row + 4], seen[row + kSide - 5]) + 0.01f);
  }
  // Nothing to hold the cutoff against but the pixel.
  const auto whole = draw(true, Samples::None);
  EXPECT_LE(between(whole), 2);
  EXPECT_NEAR(covered(whole), covered(hard), kSide / 4);
}
