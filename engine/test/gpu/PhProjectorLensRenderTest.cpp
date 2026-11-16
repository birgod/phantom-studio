#include <PhEngine.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <math/PhCameraIntrinsics.hpp>
#include <render/PhLighting3d.hpp>
#include <render/PhPostProcessChain.hpp>
#include <resource/3d/PhLitMaterial3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dRenderer.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhProjectorComponent3d.hpp>

#include <cmath>
#include <iostream>
#include <memory>
#include <vector>

#include <gtest/gtest.h>

// A projector's lens bends what it throws, and the scene draws it so: a spot
// at one pixel of its picture lands where that pixel's ray through the lens
// meets the floor. Where that is, is worked out here from the lens's own
// arithmetic (PhCameraIntrinsics), not from the shader's, and the two have to
// agree.
namespace {

constexpr int kSize = 256;
constexpr int kProjectorWidth = 64;
constexpr int kProjectorHeight = 48;

class PhProjectorLensRender : public ::testing::Test {
protected:
  static bool _engineReady;
  static void SetUpTestSuite() {
    _engineReady = PhEngine::getInstance().initialize();
  }
  static void TearDownTestSuite() {
    if (_engineReady)
      PhEngine::getInstance().finalize();
  }
  void SetUp() override {
    if (!_engineReady)
      GTEST_SKIP() << "engine init failed (no display/GPU)";
  }
};

bool PhProjectorLensRender::_engineReady = false;

PhCameraIntrinsics bentLens() {
  PhCameraIntrinsics k;
  k.width = kProjectorWidth;
  k.height = kProjectorHeight;
  k.fx = 60.0f;
  k.fy = 60.0f;
  k.cx = 33.0f;
  k.cy = 30.0f; // shifted up, as projectors are
  k.distortion = PhLensDistortion::BrownConrady;
  k.coeffs = {-0.28f, 0.06f, 0.004f, -0.003f, 0.0f, 0.0f, 0.0f, 0.0f};
  return k;
}

struct Rig {
  PhScene3d scene;
  std::vector<std::shared_ptr<void>> keepAlive;
  PhCameraComponent3d *camera = nullptr;
  PhProjectorComponent3d *projector = nullptr;

  // A floor seen from above, a projector above it pointing down, showing black
  // with white spots at `spots` (projector pixels).
  Rig(bool decal, const std::vector<PhVector2i> &spots) {
    scene.setAmbientLight(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    auto mesh = std::make_shared<PhMesh3dResource>(
        PhPrimitiveMesh3d::makePlaneGeometry(40.0f, 40.0f));
    keepAlive.push_back(mesh);
    std::shared_ptr<PhMaterial3dResource> material;
    if (decal) {
      auto unlit = std::make_shared<PhUnlitMaterial3dResource>();
      unlit->setBaseColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
      material = unlit;
    } else {
      auto lit = std::make_shared<PhLitMaterial3dResource>();
      lit->setBaseColor(PhColor(1.0f, 1.0f, 1.0f, 1.0f));
      lit->setSpecular(0.0f);
      material = lit;
    }
    keepAlive.push_back(material);
    auto *floor =
        scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Floor"));
    auto meshComponent = std::make_shared<PhMeshComponent3d>();
    meshComponent->setMesh(PhRef<PhMesh3dResource>(mesh));
    floor->addComponent(std::move(meshComponent));
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, material);
    floor->addComponent(std::move(renderer));

    auto *cameraNode =
        scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Camera"));
    auto cameraComponent = std::make_shared<PhCameraComponent3d>();
    cameraNode->addComponent(cameraComponent);
    cameraNode->transform().setPosition({0.0f, 12.0f, 0.01f});
    cameraNode->transform().lookAt(PhVector3f::Zero());
    cameraComponent->setResolution({kSize, kSize});
    cameraComponent->setPerspective(75.0f, 0.1f, 100.0f);
    camera = cameraComponent.get();
    scene.setRuntimeCamera(camera);

    auto image = PhImage::createSolid(kProjectorWidth, kProjectorHeight,
                                      PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    for (const PhVector2i &spot : spots)
      for (int dy = -1; dy <= 1; ++dy)
        for (int dx = -1; dx <= 1; ++dx)
          image->setPixel(spot.x() + dx, spot.y() + dy,
                          PhColor(1.0f, 1.0f, 1.0f, 1.0f));
    auto texture = std::make_shared<PhImageTextureResource>();
    texture->setImage(image);
    texture->setMinFilter(PhTextureFilter::Nearest);
    texture->setMagFilter(PhTextureFilter::Nearest);
    texture->prepareGpuResources();
    keepAlive.push_back(texture);

    auto *node =
        scene.getRootNode()->addChild(std::make_unique<PhNode3d>("Projector"));
    node->transform().setPosition({0.4f, 5.0f, -0.3f});
    node->transform().lookAt(PhVector3f(0.4f, 0.0f, -0.29f));
    auto projectorComponent = std::make_shared<PhProjectorComponent3d>();
    projectorComponent->setNearPlane(0.1f);
    projectorComponent->setFarPlane(40.0f);
    projectorComponent->setIntrinsics(bentLens());
    projectorComponent->setIntensity(decal ? 1.0f : 30.0f);
    projectorComponent->setTexture(PhRef<PhTextureResource>(texture));
    if (decal)
      projectorComponent->setShadingMode(
          PhProjectorComponent3d::ShadingMode::Decal);
    projector = projectorComponent.get();
    node->addComponent(std::move(projectorComponent));
  }

  std::unique_ptr<PhImage> render() {
    PhScene3dRenderer renderer;
    renderer.setSize(kSize, kSize);
    renderer.setClearColor(PhColor(0.0f, 0.0f, 0.0f, 1.0f));
    renderer.postProcess().setToneMapping(PhToneMapping::None);
    renderer.postProcess().setFxaaEnabled(false);
    if (!renderer.render(scene) || !renderer.image())
      return nullptr;
    const PhImage &drawn = *renderer.image();
    auto copy = std::make_unique<PhImage>(drawn.width(), drawn.height(),
                                          drawn.format());
    std::copy_n(drawn.data(), drawn.totalBytes(), copy->data());
    return copy;
  }

  // Where projector pixel (u, v) lands in the camera's picture: its ray --
  // through the lens if `bent` -- to the floor, and into the camera.
  PhVector2f expected(float u, float v, bool bent) const {
    const PhCameraIntrinsics k = bentLens();
    PhVector2f n((u - k.cx) / k.fx, (v - k.cy) / k.fy);
    if (bent)
      n = k.undistort(n);
    const float px = n.x() * k.fx + k.cx;
    const float py = n.y() * k.fy + k.cy;
    const PhVector4f ndc(2.0f * (px + 0.5f) / k.width - 1.0f,
                         1.0f - 2.0f * (py + 0.5f) / k.height, 0.5f, 1.0f);
    const Eigen::Matrix4f inverse =
        projector->getViewProjectionMatrix().toEigen().inverse();
    Eigen::Vector4f a = inverse * Eigen::Vector4f(ndc.x(), ndc.y(), 0.1f, 1.0f);
    Eigen::Vector4f b = inverse * Eigen::Vector4f(ndc.x(), ndc.y(), 0.9f, 1.0f);
    const Eigen::Vector3f from = a.head<3>() / a.w();
    const Eigen::Vector3f to = b.head<3>() / b.w();
    const float t = from.y() / (from.y() - to.y());
    const Eigen::Vector3f hit = from + t * (to - from);
    const Eigen::Vector4f clip = camera->getViewProjectionMatrix().toEigen() *
                                 Eigen::Vector4f(hit.x(), hit.y(), hit.z(), 1);
    const float x = clip.x() / clip.w();
    const float y = clip.y() / clip.w();
    return {(x * 0.5f + 0.5f) * kSize - 0.5f, (0.5f - y * 0.5f) * kSize - 0.5f};
  }
};

// The middle of what is lit within `reach` pixels of `near`, or (-1, -1).
PhVector2f spotNear(const PhImage &image, const PhVector2f &near, int reach) {
  double sum = 0.0, sx = 0.0, sy = 0.0;
  for (int y = std::max(0, static_cast<int>(near.y()) - reach);
       y <= std::min(image.height() - 1, static_cast<int>(near.y()) + reach);
       ++y)
    for (int x = std::max(0, static_cast<int>(near.x()) - reach);
         x <= std::min(image.width() - 1, static_cast<int>(near.x()) + reach);
         ++x) {
      const PhColor c = image.getPixel(x, y);
      const double light = c.r + c.g + c.b;
      if (light < 0.15)
        continue;
      sum += light;
      sx += light * x;
      sy += light * y;
    }
  if (sum <= 0.0)
    return {-1.0f, -1.0f};
  return {static_cast<float>(sx / sum), static_cast<float>(sy / sum)};
}

const std::vector<PhVector2i> kSpots = {
    {4, 4}, {59, 5}, {6, 43}, {58, 42}, {33, 24}};

void expectSpotsLandThroughTheLens(bool decal) {
  Rig rig(decal, kSpots);
  const auto image = rig.render();
  if (!image)
    GTEST_SKIP() << "offscreen render unavailable";
  for (const PhVector2i &spot : kSpots) {
    const PhVector2f bent = rig.expected(spot.x(), spot.y(), true);
    const PhVector2f straight = rig.expected(spot.x(), spot.y(), false);
    const PhVector2f seen = spotNear(*image, bent, 6);
    std::cout << (decal ? "decal " : "light ") << spot.x() << "," << spot.y()
              << ": seen " << seen.x() << "," << seen.y() << " bent "
              << bent.x() << "," << bent.y() << " straight " << straight.x()
              << "," << straight.y() << "\n";
    ASSERT_GE(seen.x(), 0.0f) << "nothing lit where pixel " << spot.x() << ","
                              << spot.y() << " lands through the lens";
    EXPECT_LT((seen - bent).norm(), 0.8f) << spot.x() << "," << spot.y();
  }
  // The corners are bent well away from where a straight lens puts them: the
  // test can tell one from the other.
  EXPECT_GT((rig.expected(4, 4, true) - rig.expected(4, 4, false)).norm(),
            6.0f);
}

} // namespace

TEST_F(PhProjectorLensRender, ItsLightLandsThroughTheLens) {
  expectSpotsLandThroughTheLens(false);
}

TEST_F(PhProjectorLensRender, ItsDecalLandsThroughTheLens) {
  expectSpotsLandThroughTheLens(true);
}

// Turned off, the light is thrown straight, and none lands outside the
// straight frustum.
TEST_F(PhProjectorLensRender, NotDrawnItIsThrownStraight) {
  Rig rig(false, kSpots);
  rig.projector->setDrawDistortion(false);
  const auto image = rig.render();
  if (!image)
    GTEST_SKIP() << "offscreen render unavailable";
  const PhVector2f straight = rig.expected(4, 4, false);
  const PhVector2f seen = spotNear(*image, straight, 6);
  EXPECT_LT((seen - straight).norm(), 0.8f);
  EXPECT_LT(spotNear(*image, rig.expected(4, 4, true), 2).x(), 0.0f)
      << "light where only the bent lens would put it";
}

// What is rendered for it to show is what a camera with its lens would see,
// so that what it throws lands straight.
TEST_F(PhProjectorLensRender, ItsPictureIsBentByItsLens) {
  Rig rig(false, {});
  PhNode3d rigNode("Eye");
  PhCameraComponent3d eye;
  rig.projector->aimEye(rigNode, eye);
  EXPECT_EQ(eye.getIntrinsics().distortion, PhLensDistortion::BrownConrady);
  EXPECT_FLOAT_EQ(eye.getIntrinsics().coeffs[0], bentLens().coeffs[0]);
  EXPECT_TRUE(eye.bendsPicture());
  rig.projector->setDrawDistortion(false);
  rig.projector->aimEye(rigNode, eye);
  EXPECT_FALSE(eye.bendsPicture());
}

// What the shading is handed for the lens: the wider frame takes in every
// pixel's ray, and the frame's own matrix is the straight one widened.
TEST(PhProjectorLensBend, TheFrameTakesInEveryPixel) {
  PhMatrix4f overscan;
  const PhCameraIntrinsics k = bentLens();
  const PhProjectorLensBend bend = phProjectorLensBend(k, overscan);
  ASSERT_TRUE(bend.bends);
  const PhIdealFrame straight = k.straightFrame();
  EXPECT_LT(bend.frame[0], straight.left);
  EXPECT_LT(bend.frame[1], straight.top);
  EXPECT_GT(bend.frame[0] + bend.frame[2], straight.right);
  EXPECT_GT(bend.frame[1] + bend.frame[3], straight.bottom);
  for (int y = 0; y < k.height; y += 7)
    for (int x = 0; x < k.width; x += 7) {
      const PhVector2f ray =
          k.undistort(PhVector2f((x - k.cx) / k.fx, (y - k.cy) / k.fy));
      EXPECT_GE(ray.x(), bend.frame[0] - 1e-5f);
      EXPECT_LE(ray.x(), bend.frame[0] + bend.frame[2] + 1e-5f);
    }
  PhCameraIntrinsics straightLens = k;
  straightLens.distortion = PhLensDistortion::None;
  EXPECT_FALSE(phProjectorLensBend(straightLens, overscan).bends);
  EXPECT_TRUE(overscan.isIdentity());
  PhCameraIntrinsics fisheye = k;
  fisheye.distortion = PhLensDistortion::KannalaBrandt4;
  EXPECT_FALSE(phProjectorLensBend(fisheye, overscan).bends);
}
