#pragma once

#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhMesh3d.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhMaterial3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>

#include <algorithm>
#include <cmath>
#include <cstdlib>
#include <functional>
#include <memory>
#include <string>
#include <vector>

#include <gtest/gtest.h>

// A plane whose normal map leans it all one way is to look as one whose
// vertices lean that way by themselves, however its picture lies on it and
// whichever side of it is seen.

class PhNormalMapRender : public ::testing::Test {
protected:
  using Vertex = PhMesh3d::Vertex;
  using Texture = std::shared_ptr<PhImageTextureResource>;
  // A double-sided material, with a normal map or without one.
  using Look =
      std::function<std::shared_ptr<PhMaterial3dResource>(const Texture &)>;

  static inline bool _engineReady = false;
  static void SetUpTestSuite() {
    _engineReady = PhEngine::instance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::instance().finalize();
  }

  PhScene3d scene;
  std::vector<PhLightComponent3d *> lights; // from above, from below

  // Seen from above, and lit from both sides, less from below.
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
    scene.setAmbientLight(PhColor(0.1f, 0.1f, 0.1f, 1.0f));
    auto *eye = add("Camera");
    auto camera = std::make_shared<PhCameraComponent3d>();
    eye->addComponent(camera);
    eye->transform().setPosition({0.5f, 3.0f, -2.0f});
    eye->transform().lookAt(PhVector3f::Zero());
    camera->setResolution({64, 64});
    camera->setPerspective(40.0f, 0.1f, 100.0f);
    scene.setRuntimeCamera(camera.get());
    light({3.0f, 3.0f, -2.0f}, 1.5f);
    light({3.0f, -3.0f, -2.0f}, 0.9f);
  }

  PhNode3d *add(const char *name) {
    return scene.rootNode()->addChild(std::make_unique<PhNode3d>(name));
  }
  void light(const PhVector3f &from, float intensity) {
    auto *node = add("Light");
    node->transform().setPosition(from);
    node->transform().lookAt(PhVector3f::Zero());
    auto light = std::make_shared<PhLightComponent3d>();
    light->setLightType(PhLightComponent3d::LightType::Directional);
    light->setCastShadows(false);
    light->setIntensity(intensity);
    lights.push_back(light.get());
    node->addComponent(light);
  }

  // Leaning to the right and up of the picture.
  static constexpr float kRight = 0.3f;
  static constexpr float kUp = 0.2f;
  static float kOut() { return std::sqrt(1.0f - kRight * kRight - kUp * kUp); }

  static Texture leaning() {
    auto image = std::make_shared<PhImage>(8, 8, PhPixelFormat::RGBA8);
    for (int y = 0; y < 8; ++y)
      for (int x = 0; x < 8; ++x)
        image->setPixel(x, y,
                        PhColor(kRight * 0.5f + 0.5f, kUp * 0.5f + 0.5f,
                                kOut() * 0.5f + 0.5f, 1.0f));
    auto texture = std::make_shared<PhImageTextureResource>();
    texture->setImage(image);
    texture->prepareGpuResources();
    return texture;
  }

  // The picture on the plane goes right along -x and up along -z, or the other
  // way. `leant`: its vertices face where the map would have it face.
  static std::shared_ptr<PhMesh3d> plane(bool mirrorU, bool mirrorV,
                                         bool leant) {
    const auto made = PhPrimitiveMesh3d::makePlaneGeometry(2.0f, 2.0f);
    std::vector<Vertex> vertices(made->vertices().begin(),
                                 made->vertices().end());
    for (Vertex &vertex : vertices) {
      if (mirrorU)
        vertex.texCoord.x() = 1.0f - vertex.texCoord.x();
      if (mirrorV)
        vertex.texCoord.y() = 1.0f - vertex.texCoord.y();
      if (leant)
        vertex.normal = PhVector3f(mirrorU ? kRight : -kRight, kOut(),
                                   mirrorV ? kUp : -kUp);
    }
    made->setVertexData(
        PhByteArray(reinterpret_cast<const uint8_t *>(vertices.data()),
                    vertices.size() * sizeof(Vertex)),
        uint32_t(vertices.size()));
    return made;
  }

  struct Pose {
    const char *name;
    PhVector3f turn;
    PhVector3f scale;
  };
  static const std::vector<Pose> &poses() {
    static const std::vector<Pose> all = {
        {"as it is", {0.0f, 0.0f, 0.0f}, {1.0f, 1.0f, 1.0f}},
        {"mirrored", {0.0f, 0.0f, 0.0f}, {-1.0f, 1.0f, 1.0f}},
        {"from behind", {0.0f, 0.0f, 180.0f}, {1.0f, 1.0f, 1.0f}},
        {"mirrored, from behind", {0.0f, 0.0f, 180.0f}, {-1.0f, 1.0f, 1.0f}}};
    return all;
  }

  // What is in the middle of the picture.
  PhColor seen(std::shared_ptr<PhMesh3d> mesh,
               std::shared_ptr<PhMaterial3dResource> look, const Pose &pose) {
    auto *node = add("Plane");
    auto resource = std::make_shared<PhMesh3dResource>(std::move(mesh));
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(PhRef<PhMesh3dResource>(resource));
    node->addComponent(std::move(shape));
    auto shown = std::make_shared<PhMeshRendererComponent3d>();
    shown->setMaterials({std::move(look)});
    node->addComponent(std::move(shown));
    node->setEulerAngles(pose.turn);
    node->transform().setScale(pose.scale);

    PhScene3dRenderer renderer;
    renderer.setSize(64, 64);
    renderer.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    const bool drawn = renderer.render(scene) && renderer.image();
    EXPECT_TRUE(drawn);
    const PhColor color = drawn ? renderer.image()->getPixel(32, 32)
                                : PhColor(-1.0f, -1.0f, -1.0f, 1.0f);
    node->setActive(false);
    return color;
  }
  static float apart(const PhColor &a, const PhColor &b) {
    return std::max(
        {std::abs(a.r - b.r), std::abs(a.g - b.g), std::abs(a.b - b.b)});
  }

  void expectLeansAsItsVerticesWould(const Look &look) {
    const Texture map = leaning();
    for (const Pose &pose : poses()) {
      // The four are told apart, or this says nothing.
      std::vector<PhColor> ways;
      for (const bool mirrorU : {false, true})
        for (const bool mirrorV : {false, true}) {
          SCOPED_TRACE(std::string(pose.name) +
                       (mirrorU ? ", u mirrored" : "") +
                       (mirrorV ? ", v mirrored" : ""));
          const PhColor want =
              seen(plane(mirrorU, mirrorV, true), look(nullptr), pose);
          const PhColor is =
              seen(plane(mirrorU, mirrorV, false), look(map), pose);
          EXPECT_LT(apart(is, want), 0.012f) << is.r << " and not " << want.r;
          for (const PhColor &other : ways)
            EXPECT_GT(apart(want, other), 0.02f);
          ways.push_back(want);
        }
    }
  }

  // Lying the same way round it is as bright whichever side of it is up: the
  // light that falls on the side that is seen lights it.
  void expectLitOnTheSideThatIsSeen(const Look &look) {
    std::vector<PhColor> sides;
    for (const Pose &pose : poses())
      sides.push_back(seen(plane(false, false, false), look(nullptr), pose));
    for (size_t i = 1; i < sides.size(); ++i)
      EXPECT_LT(apart(sides[0], sides[i]), 0.012f)
          << poses()[i].name << ": " << sides[i].r << " and not " << sides[0].r;
  }
};
