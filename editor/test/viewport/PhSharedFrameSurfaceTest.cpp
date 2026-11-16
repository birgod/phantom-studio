#include "viewport/PhSharedFrameSurface.hpp"

#include <PhEditor.hpp>
#include <PhEngine.hpp>
#include <core/PhImage.hpp>
#include <gpu/PhGpuCommandBuffer.hpp>
#include <gpu/PhGpuDevice.hpp>
#include <gpu/PhGpuServer.hpp>
#include <gpu/PhGpuSharedSwapchain.hpp>
#include <gpu/PhGpuTexture.hpp>

#include <QCoreApplication>
#include <QElapsedTimer>
#include <QGuiApplication>
#include <QImage>
#include <QQuickItem>
#include <QQuickWindow>
#include <QSGSimpleTextureNode>
#include <atomic>
#include <chrono>
#include <functional>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::getInstance()), true);
} // namespace

// The textures a view shares with the engine, with Qt Quick's own renderer on
// the other side of them: whatever it is on this machine -- Direct3D 12,
// Vulkan, Metal.
namespace {

constexpr int kTextureSize = 64;
constexpr int kWindowSize = 256;

// What a scene view's node does with a surface, and no more: shows whichever
// of its textures holds the newest picture.
class SurfaceNode : public QSGSimpleTextureNode {
public:
  // The wrappers before the surface: they stand for its textures.
  ~SurfaceNode() override { qDeleteAll(textures); }

  std::shared_ptr<PhSharedFrameSurface> surface;
  std::vector<QSGTexture *> textures;
};

class SurfaceItem : public QQuickItem {
public:
  SurfaceItem() { setFlag(ItemHasContents); }

  // The scene graph has been asked for a device, and for textures on it.
  bool asked() const { return _asked.load(); }
  // Null when the renderer has none to share.
  std::shared_ptr<PhSharedFrameSurface> surface() const {
    std::lock_guard lock(_mutex);
    return _surface;
  }
  // The picture on screen, or zero before there is one.
  uint64_t shownFrame() const { return _shownFrame.load(); }

protected:
  QSGNode *updatePaintNode(QSGNode *oldNode, UpdatePaintNodeData *) override {
    auto *node = static_cast<SurfaceNode *>(oldNode);
    std::shared_ptr<PhSharedFrameSurface> surface;
    {
      std::lock_guard lock(_mutex);
      if (!_asked) {
        _surface = PhSharedFrameSurface::create(
            PhSharedFrameSurface::deviceOf(window()),
            QSize(kTextureSize, kTextureSize));
        _asked = true;
      }
      surface = _surface;
    }
    if (!surface)
      return node;

    const auto shown = surface->swapchain()->acquireForRead();
    if (shown.index < 0)
      return node;
    if (!node) {
      node = new SurfaceNode;
      node->surface = surface;
      node->textures.assign(surface->swapchain()->textureCount(), nullptr);
      node->setTextureCoordinatesTransform(QSGSimpleTextureNode::NoTransform);
      // Every pixel of the window is one texel's colour, not a blend of two.
      node->setFiltering(QSGTexture::Nearest);
    }
    QSGTexture *&slot = node->textures[shown.index];
    if (!slot)
      slot = surface->createTexture(shown.index, window());
    if (!slot) {
      // A node with no texture is not one the renderer can draw.
      delete node;
      return nullptr;
    }
    if (node->texture() != slot) {
      node->setTexture(slot);
      node->markDirty(QSGNode::DirtyMaterial);
    }
    node->setRect(boundingRect());
    _shownFrame = shown.frameIndex;
    return node;
  }

private:
  mutable std::mutex _mutex;
  std::shared_ptr<PhSharedFrameSurface> _surface;
  std::atomic<bool> _asked{false};
  std::atomic<uint64_t> _shownFrame{0};
};

// A colour to each corner, so that a picture upside down, mirrored, or with
// its red and blue the wrong way round is each a different wrong picture.
const QColor kTopLeft(255, 0, 0);
const QColor kTopRight(0, 255, 0);
const QColor kBottomLeft(0, 0, 255);
const QColor kBottomRight(255, 255, 255);

PhImage quadrants() {
  PhImage image;
  image.resize(kTextureSize, kTextureSize, PhImage::Format::RGBA8);
  for (int y = 0; y < kTextureSize; ++y)
    for (int x = 0; x < kTextureSize; ++x) {
      const bool left = x < kTextureSize / 2;
      const bool top = y < kTextureSize / 2;
      const QColor &color = top ? (left ? kTopLeft : kTopRight)
                                : (left ? kBottomLeft : kBottomRight);
      uint8_t *pixel = image.data() + (y * kTextureSize + x) * 4;
      pixel[0] = static_cast<uint8_t>(color.red());
      pixel[1] = static_cast<uint8_t>(color.green());
      pixel[2] = static_cast<uint8_t>(color.blue());
      pixel[3] = 255;
    }
  return image;
}

bool waitFor(const std::function<bool()> &done, int timeoutMs = 5000) {
  QElapsedTimer timer;
  timer.start();
  while (!done()) {
    if (timer.elapsed() > timeoutMs)
      return false;
    QCoreApplication::processEvents();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  }
  return true;
}

struct EngineScope {
  ~EngineScope() { PhEngine::getInstance().finalize(); }
};

} // namespace

// Manual check of a view's shared textures from one end to the other: opens a
// real window, has the engine draw a picture into the textures the window's
// scene graph made, and reads back what the window shows. Disabled by default
// (needs a display); run with:
//   ./PhSharedFrameSurfaceTest --gtest_also_run_disabled_tests
TEST(PhSharedFrameSurface, DISABLED_AViewShowsWhatTheEngineDrew) {
  int argc = 1;
  char name[] = "PhSharedFrameSurfaceTest";
  char *argv[] = {name, nullptr};
  PhEditor::configureQtQuickGraphicsApi();
  QGuiApplication app(argc, argv);

  if (!PhEngine::getInstance().initialize())
    GTEST_SKIP() << "engine init failed (no display/GPU)";
  EngineScope engine;
  auto *gpu = PhEngine::getInstance().findSubsystem<PhGpuServer>();
  PhGpuDevice *device = gpu ? gpu->getDevice() : nullptr;
  ASSERT_NE(device, nullptr);
  // As the editor does, between the engine's device and Qt Quick's.
  PhSharedFrameSurface::useEngineAdapter();

  QQuickWindow window;
  window.resize(kWindowSize, kWindowSize);
  SurfaceItem item;
  item.setParentItem(window.contentItem());
  item.setSize(QSizeF(kWindowSize, kWindowSize));
  window.show();
  ASSERT_TRUE(waitFor([&] { return item.asked(); }))
      << "the window was never drawn";
  const auto surface = item.surface();
  if (!surface)
    GTEST_SKIP() << "Qt Quick's renderer has no textures to share";
  ASSERT_EQ(surface->swapchain()->textureCount(),
            PhGpuSharedSwapchain::kTextureCount);

  // The engine's half: open the view's textures, and draw into one.
  const PhImage image = quadrants();
  PhGpuSharedSwapchainWriter writer;
  {
    std::lock_guard gpuLock(PhGpuServer::renderMutex());
    ASSERT_TRUE(writer.bind(surface->swapchain(), *device))
        << "the engine's device cannot open what Qt Quick's made";
    auto source = device->newTexture();
    source->setFormat(PhGpuTextureFormat::RGBA8);
    source->setUsage(PhGpuTextureUsage::Sampler);
    source->setSize(kTextureSize, kTextureSize);
    ASSERT_TRUE(source->create());
    auto upload = device->acquireCommandBuffer();
    ASSERT_TRUE(source->uploadFromImage(*upload, image));
    ASSERT_TRUE(upload->submit());

    PhGpuTexture *target = writer.begin();
    ASSERT_NE(target, nullptr);
    auto commandBuffer = device->acquireCommandBuffer();
    ASSERT_TRUE(target->copyFrom(*commandBuffer, *source));
    writer.commit(1);
  }
  ASSERT_TRUE(writer.publish(/*wait=*/true));

  // The view's half: take the picture, and show it.
  ASSERT_TRUE(waitFor([&] {
    item.update();
    return item.shownFrame() == 1;
  })) << "the picture never reached the scene graph";
  const QImage shown = window.grabWindow();
  ASSERT_FALSE(shown.isNull());

  const auto at = [&](double x, double y) {
    return shown.pixelColor(static_cast<int>(shown.width() * x),
                            static_cast<int>(shown.height() * y));
  };
  const auto expectColor = [](const QColor &actual, const QColor &expected,
                              const char *where) {
    EXPECT_NEAR(actual.red(), expected.red(), 2) << where;
    EXPECT_NEAR(actual.green(), expected.green(), 2) << where;
    EXPECT_NEAR(actual.blue(), expected.blue(), 2) << where;
  };
  expectColor(at(0.25, 0.25), kTopLeft, "top left");
  expectColor(at(0.75, 0.25), kTopRight, "top right");
  expectColor(at(0.25, 0.75), kBottomLeft, "bottom left");
  expectColor(at(0.75, 0.75), kBottomRight, "bottom right");

  std::lock_guard gpuLock(PhGpuServer::renderMutex());
  writer.release();
}

int main(int argc, char **argv) {
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}
