// How long the editor's views of a composite and of a 2D scene take to draw,
// by what is in them and by how many pixels the screen has. Not a test: run it
// by hand before and after a change, with nothing else on the GPU. An argument
// keeps only the cases whose name contains it.
//
// Of each case the middle of its frames: what the scene's thread is held for,
// and how long it is until the GPU has finished too. And what that thread is
// held for by the first of them.
#include "PhEngine.hpp"
#include "core/PhImage.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuServer.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "resource/texture/PhImageTextureResource.hpp"
#include "scene/2d/PhNode2d.hpp"
#include "scene/2d/PhScene2d.hpp"
#include "scene/2d/PhScene2dRenderer.hpp"
#include "scene/2d/components/PhColliderComponent2d.hpp"
#include "scene/2d/components/PhRigidBodyComponent2d.hpp"
#include "scene/2d/components/PhSpriteComponent2d.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/PhSceneComposite.hpp"
#include "scene/composite/PhSceneCompositeRenderer.hpp"
#include "scene/composite/components/PhBlurLayerComponent.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"
#include "scene/composite/components/PhGlowLayerComponent.hpp"
#include "scene/composite/components/PhGroupLayerComponent.hpp"
#include "scene/composite/components/PhMotionBlurLayerComponent.hpp"
#include "scene/composite/components/PhRendererLayerComponent.hpp"
#include "scene/composite/components/PhShapeLayerComponent.hpp"
#include "scene/composite/components/PhSpriteLayerComponent.hpp"
#include "scene/composite/components/PhTextLayerComponent.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <cstdio>
#include <cstdlib>
#include <format>
#include <functional>
#include <memory>
#include <span>
#include <string>
#include <vector>

namespace {

std::string filter;

bool wanted(const std::string &name) {
  return filter.empty() || name.find(filter) != std::string::npos;
}

using Clock = std::chrono::steady_clock;

double since(Clock::time_point start) {
  return std::chrono::duration<double, std::milli>(Clock::now() - start)
      .count();
}

double middle(std::vector<double> &times) {
  std::ranges::sort(times);
  return times[times.size() / 2];
}

constexpr int kWarm = 5;
// By when every shape whose outline stays is a mesh (PhShapeLayerComponent).
constexpr int kSettled = 80;

// `frame` draws one, given its number. The first `warm` are not counted.
void bench(PhGpuDevice &device, const std::string &name,
           const std::function<void(int)> &frame, int warm = kWarm) {
  constexpr int kFrames = 40;
  std::vector<double> held, whole;
  double first = 0.0;
  for (int i = 0; i < warm + kFrames; ++i) {
    const auto start = Clock::now();
    frame(i);
    const double thread = since(start);
    if (i == 0)
      first = thread;
    device.acquireCommandBuffer()->submit(/*waitForIdle=*/true);
    if (i < warm)
      continue;
    held.push_back(thread);
    whole.push_back(since(start));
  }
  std::printf("%-44s thread %7.3f ms  whole %7.3f ms  first %8.3f ms\n",
              name.c_str(), middle(held), middle(whole), first);
  std::fflush(stdout);
}

// A view of 1104 x 666 on screens of these scales, and one that fills a 4K one.
struct View {
  const char *name;
  int width, height;
  float ratio;
};
constexpr View kViews[] = {{"100 %", 1104, 666, 1.0f},
                           {"150 %", 1656, 999, 1.5f},
                           {"200 %", 2208, 1332, 2.0f},
                           {"4K, 200 %", 3840, 2160, 2.0f}};

// As a view that shares its textures with the editor.
std::unique_ptr<PhGpuTexture> sharedOf(PhGpuDevice &device, const View &view) {
  auto texture = device.newTexture();
  texture->setFormat(PhGpuTextureFormat::RGBA8);
  texture->setSize(view.width, view.height);
  texture->setUsage(PhGpuTextureUsage::Sampler);
  return texture->create() ? std::move(texture) : nullptr;
}

std::shared_ptr<PhImageTextureResource> picture(int size) {
  auto image = std::make_shared<PhImage>(size, size, PhPixelFormat::RGBA8);
  for (int y = 0; y < size; ++y)
    for (int x = 0; x < size; ++x)
      image->setPixel(x, y,
                      PhColor(float(x) / float(size), float(y) / float(size),
                              0.5f, (x + y) % 64 < 48 ? 1.0f : 0.3f));
  auto texture = std::make_shared<PhImageTextureResource>();
  texture->pushImage(std::move(image));
  texture->update();
  return texture;
}

// Layers of one kind spread over a canvas in full HD.
struct Composite {
  PhSceneComposite scene;
  PhLayer *canvas = nullptr;
  std::vector<PhLayer *> layers;
  double now = 1.0;

  Composite() {
    canvas = scene.rootLayer()->createChild("Canvas");
    // Of a 4K one with CANVAS=4k.
    const char *size = std::getenv("CANVAS");
    canvas->setSize(size && std::string(size) == "4k"
                        ? PhVector2f(3840.0f, 2160.0f)
                        : PhVector2f(1920.0f, 1080.0f));
    auto shown = std::make_shared<PhCanvasLayerComponent>();
    // Not black, on which most blends leave nothing to be seen.
    shown->setBackgroundColor(PhColor(0.3f, 0.5f, 0.4f, 1.0f));
    canvas->addComponent(std::move(shown));
  }

  PhVector2f placeOf(size_t i, int frame) const {
    const float t = float(i) * 2.399963f + float(frame) * 0.02f;
    return {std::cos(t) * 700.0f, std::sin(t * 1.3f) * 380.0f};
  }

  // What shows `content`, without which there is nothing to see of it.
  static void show(PhLayer &layer, std::shared_ptr<PhLayerComponent> content) {
    layer.addComponent(std::move(content));
    layer.addComponent(std::make_shared<PhRendererLayerComponent>());
  }

  PhLayer *add(PhLayer *parent, const PhVector2f &size) {
    auto *layer = parent->createChild("Layer");
    layer->setSize(size);
    return layer;
  }
  PhLayer *add(const PhVector2f &size) {
    layers.push_back(add(canvas, size));
    layers.back()->setPosition(placeOf(layers.size(), 0));
    return layers.back();
  }
};

std::shared_ptr<PhShapeLayerComponent> shapeOf(int i) {
  auto shape = std::make_shared<PhShapeLayerComponent>();
  using Kind = PhShapeLayerComponent::Kind;
  constexpr Kind kKinds[] = {Kind::Rectangle, Kind::Ellipse, Kind::Star};
  shape->setKind(kKinds[i % 3]);
  shape->setFill(i % 2 ? PhShapeLayerComponent::Fill::Linear
                       : PhShapeLayerComponent::Fill::Solid);
  shape->setFillColor(PhColor(0.2f + float(i % 7) * 0.1f, 0.5f, 0.8f, 0.9f));
  shape->setLineWidth(4.0f);
  return shape;
}

// What a frame changes before it is drawn.
enum class Change { Nothing, Places, Contents };

// Or what is measured is nothing.
bool showsSomething(PhGpuDevice &device, PhLayer &canvas) {
  int width = 0, height = 0;
  const auto picture =
      canvas.getComponent<PhCanvasLayerComponent>()->renderToTexture(width,
                                                                     height);
  auto commands = device.acquireCommandBuffer();
  if (!picture || !commands || width <= 0 || height <= 0)
    return false;
  const size_t texel = phTexelBytes(picture->format());
  std::vector<uint8_t> bytes(texel * size_t(width) * size_t(height));
  if (!picture->download(*commands, bytes.data()))
    return false;
  for (size_t at = texel; at < bytes.size(); at += texel)
    if (!std::equal(bytes.begin(), bytes.begin() + texel, bytes.begin() + at))
      return true;
  return false;
}
void benchComposite(PhGpuDevice &device, const std::string &name,
                    std::span<const View> views, Change change,
                    const std::function<void(Composite &)> &fill,
                    const std::function<void(Composite &, int)> &edit = {},
                    int warm = kWarm) {
  std::unique_ptr<Composite> made;
  for (const View &view : views) {
    const std::string whole = std::format("{}, {}", name, view.name);
    if (!wanted(whole))
      continue;
    if (!made) {
      made = std::make_unique<Composite>();
      fill(*made);
      made->scene.start(); // or nothing moves
    }
    Composite &of = *made;
    of.scene.setViewportSize(static_cast<int>(float(view.width) / view.ratio),
                             static_cast<int>(float(view.height) / view.ratio));
    of.scene.fitView();
    const auto shared = sharedOf(device, view);
    PhSceneCompositeRenderer renderer;
    renderer.setSize(view.width, view.height, view.ratio);
    renderer.setSharedTarget(shared.get());
    std::vector<PhLayer *> selected;
    if (!of.layers.empty())
      selected.push_back(of.layers.front());
    of.scene.advanceContent(of.now);
    of.scene.beginRenderEpoch();
    if (!showsSomething(device, *of.canvas))
      std::printf("nothing to be seen of ");
    bench(
        device, whole,
        [&](int frame) {
          if (change != Change::Nothing)
            of.scene.beginRenderEpoch();
          if (change == Change::Places)
            for (size_t i = 0; i < of.layers.size(); ++i)
              of.layers[i]->setPosition(of.placeOf(i, frame));
          if (change == Change::Contents)
            edit(of, frame);
          of.scene.advanceContent(of.now += 1.0 / of.scene.resolvedFps());
          if (!renderer.render(of.scene, selected))
            std::printf("not drawn\n");
        },
        warm);
  }
}

void benchComposites(PhGpuDevice &device) {
  const std::span<const View> all(kViews);
  const std::span<const View> one = all.first(1);
  const auto image = picture(512);

  const auto shapes = [](int count) {
    return [count](Composite &of) {
      for (int i = 0; i < count; ++i)
        of.show(*of.add({160.0f, 160.0f}), shapeOf(i));
    };
  };
  const auto sprites = [&image](int count) {
    return [count, image](Composite &of) {
      for (int i = 0; i < count; ++i) {
        auto sprite = std::make_shared<PhSpriteLayerComponent>();
        sprite->setTexture(PhRef<PhTextureResource>(image));
        of.show(*of.add({300.0f, 300.0f}), std::move(sprite));
      }
    };
  };
  const auto texts = [](int count) {
    return [count](Composite &of) {
      for (int i = 0; i < count; ++i) {
        auto text = std::make_shared<PhTextLayerComponent>();
        text->setText(std::format("Moving titles {}", i));
        text->setFontSize(48);
        of.show(*of.add({500.0f, 80.0f}), std::move(text));
      }
    };
  };
  // A layer with something on it that is drawn on its own first.
  const auto finished = [](int count, auto make) {
    return [count, make](Composite &of) {
      for (int i = 0; i < count; ++i) {
        auto *layer = of.add({400.0f, 300.0f});
        of.show(*layer, shapeOf(i));
        layer->addComponent(make());
      }
    };
  };

  benchComposite(device, "still, 100 shapes", all, Change::Nothing,
                 shapes(100));
  // While one after the other becomes a mesh, and once they all are.
  for (const int count : {100, 500, 2000}) {
    benchComposite(device, std::format("{} new shapes move", count), one,
                   Change::Places, shapes(count));
    benchComposite(device, std::format("{} shapes move", count),
                   count == 500 ? all : one, Change::Places, shapes(count), {},
                   kSettled);
  }
  benchComposite(
      device, "100 shapes change", one, Change::Contents, shapes(100),
      [](Composite &of, int frame) {
        for (PhLayer *layer : of.layers)
          layer->getComponent<PhShapeLayerComponent>()->setCornerRadius(
              float(frame % 40));
      });
  // Drawn as paths, between others that are not.
  benchComposite(
      device, "100 shapes change between images", one, Change::Contents,
      [&](Composite &of) {
        for (int i = 0; i < 100; ++i) {
          shapes(1)(of);
          sprites(1)(of);
        }
      },
      [](Composite &of, int frame) {
        for (size_t i = 0; i < of.layers.size(); i += 2)
          of.layers[i]->getComponent<PhShapeLayerComponent>()->setCornerRadius(
              float(frame % 40));
      });
  for (const int count : {100, 500, 2000})
    benchComposite(device, std::format("{} images move", count), one,
                   Change::Places, sprites(count));
  for (const int count : {20, 100})
    benchComposite(device, std::format("{} texts move", count), one,
                   Change::Places, texts(count));
  benchComposite(device, "20 texts change", one, Change::Contents, texts(20),
                 [](Composite &of, int frame) {
                   for (PhLayer *layer : of.layers)
                     layer->getComponent<PhTextLayerComponent>()->setText(
                         std::format("Counting up {}", frame));
                 });
  for (const int count : {10, 50}) {
    using Blend = PhGroupLayerComponent::BlendMode;
    // A blend that reads what is under it takes a picture of that.
    for (const auto &[kind, blend] :
         {std::pair("groups", Blend::Normal),
          std::pair("multiplied groups", Blend::Multiply),
          std::pair("overlaid groups", Blend::Overlay)})
      benchComposite(device, std::format("{} {} move", count, kind), one,
                     Change::Places, [count, blend](Composite &of) {
                       for (int i = 0; i < count; ++i) {
                         auto *group = of.add({400.0f, 300.0f});
                         auto how = std::make_shared<PhGroupLayerComponent>();
                         how->setBlendMode(blend);
                         group->addComponent(std::move(how));
                         for (int k = 0; k < 3; ++k) {
                           auto *child = of.add(group, {160.0f, 160.0f});
                           child->setPosition({float(k - 1) * 100.0f, 0.0f});
                           of.show(*child, shapeOf(i + k));
                         }
                       }
                     });
    // Next to one another, as the letters of a title are.
    benchComposite(
        device, std::format("{} overlaid groups side by side move", count), one,
        Change::Contents,
        [count](Composite &of) {
          for (int i = 0; i < count; ++i) {
            auto *group = of.add({160.0f, 160.0f});
            auto how = std::make_shared<PhGroupLayerComponent>();
            how->setBlendMode(Blend::Overlay);
            group->addComponent(std::move(how));
            of.show(*group, shapeOf(i));
          }
        },
        [](Composite &of, int frame) {
          for (size_t i = 0; i < of.layers.size(); ++i)
            of.layers[i]->setPosition(
                {float(i % 10) * 180.0f - 810.0f + float(frame % 10),
                 float(i / 10) * 180.0f - 360.0f});
        });
    benchComposite(device, std::format("{} blurs move", count), one,
                   Change::Places, finished(count, [] {
                     auto blur = std::make_shared<PhBlurLayerComponent>();
                     blur->setRadius(20.0f);
                     return blur;
                   }));
    benchComposite(device, std::format("{} glows move", count), one,
                   Change::Places, finished(count, [] {
                     return std::make_shared<PhGlowLayerComponent>();
                   }));
    benchComposite(device, std::format("{} motion blurs move", count), one,
                   Change::Places, finished(count, [] {
                     return std::make_shared<PhMotionBlurLayerComponent>();
                   }));
  }
}

// With `plays`, each a sheet that shows another of its pictures every frame.
void bench2d(PhGpuDevice &device, int count, bool plays = false) {
  std::unique_ptr<PhScene2d> scene;
  std::vector<PhNode2d *> nodes;
  std::vector<PhSpriteComponent2d *> sprites;
  const auto image = picture(256);
  for (const View &view : kViews) {
    const std::string name = std::format(
        "2D, {} {} move, {}", count, plays ? "sheets" : "sprites", view.name);
    if (!wanted(name) || ((count != 500 || plays) && &view != kViews))
      continue;
    const auto placeOf = [&](size_t i, int frame) {
      const float t = float(i) * 2.399963f + float(frame) * 0.02f;
      return PhVector2f(std::cos(t) * 6.0f, std::sin(t * 1.3f) * 3.5f);
    };
    if (!scene) {
      scene = std::make_unique<PhScene2d>();
      for (int i = 0; i < count; ++i) {
        nodes.push_back(scene->createNode("Thing"));
        auto sprite = std::make_shared<PhSpriteComponent2d>();
        sprite->setTexture(PhRef<PhTextureResource>(image));
        if (plays) {
          sprite->setColumns(4);
          sprite->setRows(4);
        }
        sprites.push_back(sprite.get());
        nodes.back()->addComponent(std::move(sprite));
      }
    }
    const auto shared = sharedOf(device, view);
    PhScene2dRenderer renderer;
    renderer.setSize(view.width, view.height, view.ratio);
    renderer.setSharedTarget(shared.get());
    scene->setViewCenter({0.0f, 0.0f});
    scene->setViewScale(float(view.height) / view.ratio / 10.0f);
    PhNode2d *const selected[] = {nodes.front()};
    bench(device, name, [&](int frame) {
      scene->beginRenderEpoch();
      for (size_t i = 0; i < nodes.size(); ++i)
        nodes[i]->setPosition(placeOf(i, frame));
      if (plays)
        for (PhSpriteComponent2d *sprite : sprites)
          sprite->setFrame(frame % 16);
      scene->updateContent();
      if (!renderer.renderEditor(*scene, selected))
        std::printf("not drawn\n");
    });
  }
}

// A wide world of things in groups of a hundred, of which a view shows all or
// a hundredth.
void benchWorld(PhGpuDevice &device, int count) {
  const std::string name = std::format("2D world of {}", count);
  if (!wanted(name))
    return;
  constexpr int kGroup = 100;
  PhScene2d scene;
  const auto image = picture(256);
  const int across = static_cast<int>(std::ceil(std::sqrt(count)));
  const auto side = static_cast<float>(across);
  std::vector<PhNode2d *> groups, nodes;
  for (int i = 0; i < count; ++i) {
    if (i % kGroup == 0)
      groups.push_back(scene.createNode("Group"));
    nodes.push_back(groups.back()->createChild("Thing"));
    nodes.back()->setPosition(
        {float(i % across) - side * 0.5f, float(i / across) - side * 0.5f});
    auto sprite = std::make_shared<PhSpriteComponent2d>();
    sprite->setTexture(PhRef<PhTextureResource>(image));
    sprite->setPixelsPerUnit(320.0f);
    nodes.back()->addComponent(std::move(sprite));
  }
  scene.load(); // or their content is not kept up
  const View &view = kViews[0];
  const auto shared = sharedOf(device, view);
  PhScene2dRenderer renderer;
  renderer.setSize(view.width, view.height, view.ratio);
  renderer.setSharedTarget(shared.get());
  const auto look = [&](float part, int frame) {
    scene.setViewCenter({0.01f * float(frame), 0.0f});
    scene.setViewScale(float(view.height) / (side * part));
  };
  const auto draw = [&](std::span<PhNode2d *const> selected) {
    scene.beginRenderEpoch();
    scene.updateContent();
    if (!renderer.renderEditor(scene, selected))
      std::printf("not drawn\n");
  };
  const std::span<PhNode2d *const> one(nodes.data(), 1);
  const auto half = std::span<PhNode2d *const>(nodes).first(nodes.size() / 2);
  bench(device, name + ", all of it", [&](int frame) {
    look(1.0f, frame);
    draw(one);
  });
  bench(device, name + ", a hundredth", [&](int frame) {
    look(0.1f, frame);
    draw(one);
  });
  bench(device, name + ", a hundredth, one moves", [&](int frame) {
    nodes[0]->setPosition({0.01f * float(frame), 0.0f});
    draw(one);
  });
  bench(device, name + ", a hundredth, all move", [&](int frame) {
    for (PhNode2d *group : groups)
      group->setPosition({0.01f * float(frame), 0.0f});
    draw(one);
  });
  bench(device, name + ", a hundredth, half selected",
        [&](int) { draw(half); });
  scene.start();
  bench(device, name + ", a hundredth, plays", [&](int) {
    scene.update(1.0 / 60.0);
    draw(one);
  });
  scene.stop();
  bench(device, name + ", picked at a point",
        [&](int frame) { (void)scene.pickNode({0.01f * float(frame), 0.0f}); });
  bench(device, name + ", picked in a rectangle",
        [&](int) { (void)scene.pickNodesInRect({0.0f, 0.0f}, {2.0f, 2.0f}); });
}

// Boxes that fall on a floor while it plays, and tiles that stay where they
// are, each on a node of its own or all below one body.
void benchPhysics(PhGpuDevice &device, int boxes, int tiles, bool below) {
  const std::string name = std::format("2D physics, {} boxes, {} tiles{}",
                                       boxes, tiles, below ? " of a body" : "");
  if (!wanted(name))
    return;
  PhScene2d scene;
  const auto add = [](PhNode2d &parent, const PhVector2f &at,
                      const PhVector2f &size) {
    auto *node = parent.createChild("Box");
    node->setPosition(at);
    auto collider = std::make_shared<PhColliderComponent2d>();
    collider->setSize(size);
    node->addComponent(std::move(collider));
    return node;
  };
  constexpr int kAcross = 100;
  add(*scene.rootNode(), {0.0f, -1.0f}, {400.0f, 1.0f});
  PhNode2d *level = scene.createNode("Level");
  if (below) {
    auto body = std::make_shared<PhRigidBodyComponent2d>();
    body->setMotion(PhBody2dMotion::Static);
    level->addComponent(std::move(body));
  }
  for (int i = 0; i < tiles; ++i)
    add(*level, {float(i % kAcross), -3.0f - float(i / kAcross)}, {1.0f, 1.0f});
  for (int i = 0; i < boxes; ++i)
    add(*scene.rootNode(),
        {float(i % kAcross) * 2.0f - float(kAcross), float(i / kAcross) * 1.5f},
        {1.0f, 1.0f})
        ->addComponent(std::make_shared<PhRigidBodyComponent2d>());
  scene.load();
  scene.start();
  if (!scene.isPhysicsRunning())
    std::printf("no physics of ");
  bench(device, name, [&](int) { scene.update(1.0 / 60.0); });
  scene.stop();
}
} // namespace

int main(int argc, char **argv) {
  if (argc > 1)
    filter = argv[1];
  PhEngine &engine = PhEngine::instance();
  if (!engine.initialize()) {
    std::fprintf(stderr, "The engine did not start.\n");
    return 1;
  }
  if (PhGpuDevice *device = engine.getSubsystem<PhGpuServer>().device()) {
    std::printf("%s (%s)\n", device->deviceName().c_str(),
                device->driverName().c_str());
    benchComposites(*device);
    for (const int count : {100, 500, 2000})
      bench2d(*device, count);
    bench2d(*device, 100, /*plays=*/true);
    for (const int count : {1000, 10000, 50000})
      benchWorld(*device, count);
    for (const int count : {100, 1000, 5000})
      benchPhysics(*device, count, 0, false);
    for (const bool below : {false, true})
      for (const int count : {1000, 5000})
        benchPhysics(*device, 100, count, below);
  }
  engine.finalize();
  return 0;
}
