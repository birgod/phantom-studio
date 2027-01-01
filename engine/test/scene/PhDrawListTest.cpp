#include <PhEngine.hpp>
#include <core/PhObjectScript.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <core/PhViewOccluders.hpp>
#include <math/PhViewSides.hpp>
#include <resource/3d/PhLitMaterial3dResource.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhSurfaceMaterial3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <scene/3d/PhDrawList3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhSceneWalks3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhLookAtComponent3d.hpp>
#include <scene/3d/components/PhMediaPlayerComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshModifierComponents3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>

#include <algorithm>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <random>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// What is kept of the meshes of a scene (PhDrawList3d) is what they say when
// asked, whatever was done to them since.
namespace {

using Components = std::vector<const PhComponent3d *>;

// A material that is what a test says, and does not tell when it is another.
class PlainMaterial : public PhUnlitMaterial3dResource {
public:
  bool transparent = false;
  bool bends = false;
  bool live = false;
  int updates = 0;
  bool isTransparent() const override { return transparent; }
  bool staysOnMesh() const override { return !bends; }
  bool hasLiveTexture() const override { return live; }
  void updateTextures() override { ++updates; }
};

// Takes down what is asked of it as a step goes by, and does as it is told.
class Stepper : public PhComponent3d {
public:
  explicit Stepper(std::vector<std::string> &told, std::string name)
      : told(told), name(std::move(name)) {}
  std::function<void()> act;
  void onUpdateContent() override {
    told.push_back(name);
    if (act)
      act();
  }
  void peelPose() override { told.push_back("-" + name); }
  void lateUpdateContent() override { told.push_back("+" + name); }

private:
  std::vector<std::string> &told;
  std::string name;
};

// A script that has none of the hooks.
class Idle : public PhObjectScript {
public:
  PhTypeInfo *type() const override { return nullptr; }
  void load() override {}
  void start() override {}
  void stop() override {}
  void unload() override {}
  bool reload() override { return true; }
  std::optional<PhVariant> callHook(std::string_view,
                                    std::span<const PhVariant>) override {
    return std::nullopt;
  }
};

class PhDrawListTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    PhEngineConfig config;
    config.display = PhEngineDisplay::Off;
    config.gpu = PhEngineGpu::Off;
    ASSERT_TRUE(PhEngine::instance().initialize(config));
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  static std::shared_ptr<PhMesh3dResource> cube(float size) {
    auto mesh = std::make_shared<PhMesh3dResource>();
    mesh->setMesh(PhPrimitiveMesh3d::makeBoxGeometry(size, size, size));
    return mesh;
  }
  PhNode3d *put(PhNode3d *on, std::shared_ptr<PhMesh3dResource> mesh,
                float x = 0.0f) {
    PhNode3d *node = on->createChild("Part");
    auto shape = std::make_shared<PhMeshComponent3d>();
    shape->setMesh(std::move(mesh));
    node->addComponent(shape);
    auto renderer = std::make_shared<PhMeshRendererComponent3d>();
    renderer->setMaterialAt(0, plain);
    node->addComponent(renderer);
    node->transform().setPosition(PhVector3f(x, 0.0f, 0.0f));
    return node;
  }
  static PhMeshRendererComponent3d &rendererOf(PhNode3d *node) {
    return *node->getComponent<PhMeshRendererComponent3d>();
  }

  void SetUp() override {
    group = scene.rootNode()->createChild("Group");
    one = put(group, shared, 1.0f);
    two = put(group, shared, -30.0f);
    under = put(one, own, 2.0f);
    scene.load();
    PhMatrix4f view = PhMatrix4f::Zero(); // 10 to each side
    view(0, 0) = view(1, 1) = 0.1f;
    view(3, 3) = 1.0f;
    sides = std::make_unique<PhViewSides>(view);
  }

  // The list against the tree gone through anew.
  void expectSame(const char *when) {
    SCOPED_TRACE(when);
    const PhViewSides *const both[] = {nullptr, sides.get()};
    for (const bool editor : {true, false})
      for (const uint32_t layers : {1u, 2u})
        for (const PhViewSides *of : both) {
          const PhDrawList3d::Wanted wanted{editor, layers, of};
          for (const PhRender3dPass pass :
               {PhRender3dPass::Opaque, PhRender3dPass::Transparent,
                PhRender3dPass::Overlay}) {
            const auto draws = [&](const PhComponent3d &each) {
              return hasSomething(each) && each.drawsInPass(pass) &&
                     (!of || of->mayShow(each.drawnBounds()));
            };
            const auto shown = list.inPass(scene, pass, wanted);
            EXPECT_EQ(taken(shown, draws), walked(editor, layers, draws));
            for (const PhDrawList3d::Shown &each : shown)
              expectKnown(each);
          }
          const auto casts = [&](const PhComponent3d &each) {
            return each.depthSignature() != 0 &&
                   (!of || of->mayShow(each.drawnBounds()));
          };
          Components depths;
          for (const PhComponent3d *each :
               taken(list.inDepth(scene, wanted), casts))
            if (casts(*each))
              depths.push_back(each);
          EXPECT_EQ(depths, walked(editor, layers, casts));
        }

    Components casters;
    for (const PhDrawList3d::Caster &each : list.casters(scene, true)) {
      const PhComponent3d &component = *each.component;
      if (component.depthSignature() == 0) {
        EXPECT_TRUE(each.isAsked);
        continue;
      }
      casters.push_back(&component);
      if (each.isAsked) {
        EXPECT_EQ(each.mesh.mesh, nullptr);
        continue;
      }
      EXPECT_EQ(each.serial, component.serial());
      expectPlaced(each.mesh, component);
      EXPECT_EQ(each.triangles, component.depthTriangles());
      const PhAABB bounds = component.drawnBounds();
      EXPECT_EQ(each.bounds.isValid(), bounds.isValid());
      if (bounds.isValid()) {
        EXPECT_EQ(each.bounds.min.toEigen(), bounds.min.toEigen());
        EXPECT_EQ(each.bounds.max.toEigen(), bounds.max.toEigen());
      }
    }
    EXPECT_EQ(casters, walked(true, ~0u, [](const PhComponent3d &each) {
                return each.depthSignature() != 0;
              }));

    const auto gizmos = list.gizmos(scene);
    EXPECT_EQ(Components(gizmos.begin(), gizmos.end()),
              walked(true, ~0u, [](const PhComponent3d &each) {
                return each.answersTo(PhNode::Pass::Gizmo);
              }));

    // Whatever a ray hits is among what it is said to go along.
    for (int i = 0; i < 48; ++i) {
      PhPickContext ray;
      ray.rayOrigin =
          PhVector3f(float(i % 8) * 5.0f - 32.0f, 0.1f * float(i % 5), -20.0f);
      ray.rayDirection =
          PhVector3f(0.05f * float(i / 8), 0.01f, 1.0f).normalized();
      const auto along = scene.alongRay(ray.rayOrigin, ray.rayDirection);
      Components hit;
      for (const PhComponent3d *each : along)
        if (each->pick(ray) >= 0.0f)
          hit.push_back(each);
      EXPECT_EQ(hit, walked(true, ~0u, [&](const PhComponent3d &each) {
                  return each.pick(ray) >= 0.0f;
                }));
    }

    PhAABB all;
    const auto take = [](PhAABB &bounds, const PhAABB &box) {
      if (box.isValid()) {
        bounds.expand(box.min);
        bounds.expand(box.max);
      }
    };
    std::vector<const PhMeshComponent3d *> meshes;
    std::vector<const PhComponent3d *> asked;
    PhAABB known = list.meshBounds(scene, meshes, asked);
    for (const PhMeshComponent3d *each : meshes)
      if (const auto *mesh = each->renderMesh())
        take(known,
             mesh->localBounds().transformed(each->node()->worldMatrix()));
    PhSceneWalks3d::eachShown(scene.rootNode(), [&](PhNode3d &node, uint32_t) {
      PhSceneWalks3d::eachEnabledOn(node, [&](PhComponent3d &each) {
        if (const auto *shape = dynamic_cast<PhMeshComponent3d *>(&each))
          if (const auto *mesh = shape->renderMesh())
            take(all, mesh->localBounds().transformed(node.worldMatrix()));
      });
      return true;
    });
    ASSERT_EQ(known.isValid(), all.isValid());
    if (all.isValid()) {
      EXPECT_EQ(known.min.toEigen(), all.min.toEigen());
      EXPECT_EQ(known.max.toEigen(), all.max.toEigen());
    }
  }

  // What is said of a mesh that is not to be asked is what it would say.
  static void expectKnown(const PhDrawList3d::Shown &each) {
    if (each.isAsked) {
      EXPECT_EQ(each.mesh.mesh, nullptr);
      return;
    }
    const auto &renderer =
        dynamic_cast<const PhMeshRendererComponent3d &>(*each.component);
    expectPlaced(each.mesh, renderer);
    EXPECT_EQ(each.transparentOrder, renderer.transparentOrder());
    EXPECT_EQ(each.replacesWhatIsBehind, renderer.replacesWhatIsBehind());
    EXPECT_EQ(each.readsSceneDepth, renderer.readsSceneDepth());
    EXPECT_EQ(each.readsSceneColor, renderer.readsSceneColor());
  }
  static void expectPlaced(const PhPlacedMesh3d &mesh,
                           const PhComponent3d &component) {
    const PhNode3d &node = *component.node();
    const auto &renderer =
        dynamic_cast<const PhMeshRendererComponent3d &>(component);
    EXPECT_EQ(mesh.mesh, node.getComponent<PhMeshComponent3d>()->renderMesh());
    EXPECT_EQ(mesh.layers, node.shownLayers());
    EXPECT_EQ(mesh.world.toEigen(), node.worldMatrix().toEigen());
    std::vector<std::shared_ptr<PhMaterial3dResource>> materials;
    renderer.drawnMaterials(materials);
    EXPECT_EQ(mesh.material, materials.size() == 1
                                 ? dynamic_cast<PhSurfaceMaterial3dResource *>(
                                       materials.front().get())
                                 : nullptr);
    EXPECT_EQ(mesh.staysOnMesh,
              std::ranges::all_of(materials, [](const auto &material) {
                return !material || material->staysOnMesh();
              }));
  }

  // Asked, a mesh would draw in every pass, and a renderer without one too:
  // nothing.
  static bool hasSomething(const PhComponent3d &each) {
    const auto *shape = each.node()->getComponent<PhMeshComponent3d>();
    return each.answersTo(PhNode::Pass::Draw) &&
           !dynamic_cast<const PhMeshComponent3d *>(&each) &&
           (!shape || shape->renderMesh());
  }
  template <typename Is>
  static Components taken(const std::vector<PhDrawList3d::Shown> &shown,
                          const Is &is) {
    Components all;
    for (const PhDrawList3d::Shown &each : shown)
      if (!each.isAsked || is(*each.component))
        all.push_back(each.component);
    return all;
  }
  template <typename Is>
  Components walked(bool editor, uint32_t layers, const Is &is) {
    Components all;
    PhSceneWalks3d::eachShown(
        scene.rootNode(), [&](PhNode3d &node, uint32_t in) {
          if (!editor && node.hasFlag(PhNodeFlag::EditorOnly))
            return false;
          if (in & layers)
            PhSceneWalks3d::eachEnabledOn(node, [&](PhComponent3d &each) {
              if ((editor || !each.hasFlag(PhComponentFlag::EditorOnly)) &&
                  is(each))
                all.push_back(&each);
            });
          return true;
        });
    return all;
  }
  std::map<const PhComponent3d *, uint64_t> signatures() {
    std::map<const PhComponent3d *, uint64_t> all;
    for (const PhDrawList3d::Caster &each : list.casters(scene, true))
      all[each.component] = each.signature;
    return all;
  }

  std::shared_ptr<PlainMaterial> plain = std::make_shared<PlainMaterial>();
  std::shared_ptr<PhMesh3dResource> shared = cube(1.0f);
  std::shared_ptr<PhMesh3dResource> own = cube(0.5f);
  PhScene3d scene;
  PhDrawList3d list;
  std::unique_ptr<PhViewSides> sides;
  PhNode3d *group = nullptr;
  PhNode3d *one = nullptr;   // in `sides`
  PhNode3d *two = nullptr;   // not in them
  PhNode3d *under = nullptr; // `one`
};

} // namespace

TEST_F(PhDrawListTest, ItIsWhatTheTreeSays) {
  expectSame("at first");
  EXPECT_TRUE(list.gizmos(scene).empty());

  under->transform().setPosition(PhVector3f(0.0f, 3.0f, 0.0f));
  expectSame("one moved");
  group->transform().setPosition(PhVector3f(30.0f, 0.0f, 0.0f));
  expectSame("what they are under moved");
  group->transform().setScale(PhVector3f(0.1f, 0.1f, 0.1f));
  expectSame("and is smaller");

  shared->setMesh(PhPrimitiveMesh3d::makeSphereGeometry(4.0f, 12, 6));
  expectSame("a mesh is another inside");
  two->getComponent<PhMeshComponent3d>()->setMesh(own);
  expectSame("a node has another mesh");
  own->setMesh(PhPrimitiveMesh3d::makeBoxGeometry(9.0f, 9.0f, 9.0f));
  expectSame("which is another inside then");
  shared->setMesh(PhPrimitiveMesh3d::makeBoxGeometry(2.0f, 2.0f, 2.0f));
  expectSame("and so is the one it had");
  two->getComponent<PhMeshComponent3d>()->setMesh({});
  expectSame("it has none");
  two->getComponent<PhMeshComponent3d>()->setMesh(shared);
  expectSame("and the first again");

  rendererOf(one).setCastShadows(false);
  expectSame("one casts no shadow");
  two->setLayer(2);
  expectSame("one is in another layer");
  under->moveTo(*two);
  expectSame("one is under another");
  under->setLayer(1);
  expectSame("in a layer of its own");
  under->moveTo(*one);
  expectSame("and is where it was");
  group->setActive(false);
  expectSame("none is there");
  group->setActive(true);
  rendererOf(under).setEnabled(false);
  expectSame("one does not draw");
  rendererOf(under).setEnabled(true);
  one->setFlags(one->flags() | static_cast<uint32_t>(PhNodeFlag::EditorOnly));
  expectSame("only the editor has some");

  put(two, own, 1.0f);
  expectSame("one more");
  one->takeChild(under);
  expectSame("one less");
}

TEST_F(PhDrawListTest, ItIsStillAfterAnythingInAnyOrder) {
  std::mt19937 numbers(5);
  const auto random = [&](size_t below) { return numbers() % below; };
  const auto somewhere = [&] {
    const auto off = [&] { return static_cast<float>(random(60)) - 30.0f; };
    return PhVector3f(off(), 0.1f * off(), 0.1f * off());
  };
  const auto all = [&] {
    std::vector<PhNode3d *> nodes;
    for (PhObject *object : scene.collectObjects())
      if (auto *node = dynamic_cast<PhNode3d *>(object);
          node && node != scene.rootNode())
        nodes.push_back(node);
    return nodes;
  };
  const auto clear = std::make_shared<PlainMaterial>();
  clear->transparent = true;
  std::shared_ptr<PhMesh3dResource> meshes[] = {shared, own, cube(3.0f), {}};
  for (int i = 0; i < 12; ++i)
    put(all()[random(all().size())], meshes[random(3)]);

  const auto change = [&] {
    const auto nodes = all();
    PhNode3d *const node = nodes[random(nodes.size())];
    auto *const shape = node->getComponent<PhMeshComponent3d>();
    auto *const renderer = node->getComponent<PhMeshRendererComponent3d>();
    switch (random(16)) {
    case 0: // as physics does it, in no order
      for (PhNode3d *each : nodes)
        if (random(4))
          each->transform().setPositionAndRotation(
              somewhere(), PhQuaternionf(PhVector3f::UnitY(), somewhere().x()));
      break;
    case 1:
      node->transform().setPosition(somewhere());
      break;
    case 2:
      if (shape)
        shape->setMesh(meshes[random(4)]);
      break;
    case 3:
      meshes[random(3)]->setMesh(PhPrimitiveMesh3d::makeBoxGeometry(
          static_cast<float>(1 + random(5)), 1.0f, 1.0f));
      break;
    case 4:
      if (renderer)
        renderer->setMaterialAt(static_cast<uint32_t>(random(2)),
                                random(2) ? clear : plain);
      break;
    case 5:
      if (renderer)
        renderer->setLiveMaterialAt(0, random(2) ? clear : nullptr);
      break;
    case 6:
      if (renderer)
        renderer->setCastShadows(!renderer->castShadows());
      break;
    case 7:
      if (auto *smooth = node->getComponent<PhMeshSmoothComponent3d>())
        node->removeComponent(smooth);
      else if (!random(3))
        node->addComponent(std::make_shared<PhMeshSmoothComponent3d>());
      break;
    case 8:
      if (PhComponent3d *each = node->getComponentAt(0))
        each->setScript(each->script() ? nullptr : std::make_unique<Idle>());
      break;
    case 9:
      node->setScript(node->script() ? nullptr : std::make_unique<Idle>());
      break;
    case 10:
      if (renderer)
        renderer->setEnabled(!renderer->isEnabled());
      else if (shape)
        shape->setEnabled(!shape->isEnabled());
      break;
    case 11:
      node->setLayer(static_cast<uint32_t>(random(3)));
      break;
    case 12:
      if (random(3) == 0)
        node->setActive(!node->isActive());
      break;
    case 13:
      if (nodes.size() < 24)
        put(node, meshes[random(3)])->transform().setPosition(somewhere());
      break;
    case 14:
      if (nodes.size() > 12 && node->childCount() == 0)
        node->parent()->takeChild(node);
      break;
    case 15:
      if (PhNode3d *under = nodes[random(nodes.size())]; true) {
        const PhNode3d *each = under;
        while (each && each != node)
          each = each->parent();
        if (!each)
          node->moveTo(*under);
      }
      break;
    }
  };
  for (int step = 0; step < 400 && !HasFailure(); ++step) {
    for (size_t i = 1 + random(3); i > 0; --i)
      change();
    expectSame(("step " + std::to_string(step)).c_str());
  }
}

TEST_F(PhDrawListTest, MaterialsAreAskedAsTheyAre) {
  expectSame("at first");
  plain->transparent = true;
  expectSame("the material is transparent, and does not tell");
  plain->bends = true;
  expectSame("and goes beyond the mesh");
  plain->transparent = plain->bends = false;

  const auto clear = std::make_shared<PlainMaterial>();
  clear->transparent = true;
  rendererOf(two).setMaterialAt(0, clear);
  expectSame("one has another");
  rendererOf(one).setMaterialAt(1, clear);
  expectSame("and one both");
  rendererOf(under).setLiveMaterialAt(0, clear);
  expectSame("and one for the moment");
  EXPECT_EQ(list.materials(scene).size(), 2u);
  rendererOf(under).setLiveMaterialAt(0, nullptr);
  rendererOf(one).setMaterialAt(1, plain);
  rendererOf(two).setMaterialAt(0, plain);
  expectSame("and none any more");
  EXPECT_EQ(list.materials(scene).size(), 1u);
}

// The engine's own do tell, and what they said is kept until then.
TEST_F(PhDrawListTest, AMaterialThatTellsIsAskedAgain) {
  const auto pbr = std::make_shared<PhPbrMaterial3dResource>();
  const auto lit = std::make_shared<PhLitMaterial3dResource>();
  rendererOf(one).setMaterialAt(0, pbr);
  rendererOf(two).setMaterialAt(0, lit);
  rendererOf(under).setMaterialAt(0, pbr);
  expectSame("at first");
  const auto clear = [&] {
    Components all;
    for (const auto &each : list.inPass(scene, PhRender3dPass::Transparent, {}))
      all.push_back(each.component);
    std::ranges::sort(all);
    return all;
  };
  Components both{&rendererOf(one), &rendererOf(under)};
  std::ranges::sort(both);
  EXPECT_TRUE(clear().empty());
  pbr->setTransparent(true);
  expectSame("one lets see through");
  EXPECT_EQ(clear(), both);
  pbr->setTransparent(false);
  pbr->setTransmissionWeight(0.5f);
  expectSame("or lets light through");
  EXPECT_EQ(clear(), both);
  pbr->setTransmissionWeight(0.0f);
  lit->setAdditive(true);
  expectSame("the other adds");
  EXPECT_EQ(clear(), Components{&rendererOf(two)});
  lit->setAdditive(false);
  EXPECT_TRUE(clear().empty());

  // Changed while nothing has it.
  rendererOf(two).setMaterialAt(0, plain);
  expectSame("gone");
  lit->setTransparent(true);
  expectSame("and changed");
  rendererOf(two).setMaterialAt(0, lit);
  expectSame("and back");
  EXPECT_EQ(clear(), Components{&rendererOf(two)});
}

TEST_F(PhDrawListTest, WhatIsNotAsItsMeshIsAskedItself) {
  expectSame("at first");
  auto smooth = std::make_shared<PhMeshSmoothComponent3d>();
  one->addComponent(smooth);
  expectSame("a modifier has a say in one");
  const auto isAsked = [&] {
    for (const auto &each : list.inPass(scene, PhRender3dPass::Opaque, {}))
      if (each.component == &rendererOf(one))
        return each.isAsked;
    return false;
  };
  EXPECT_TRUE(isAsked());
  smooth->setEnabled(false);
  expectSame("and is switched off");
  one->removeComponent(smooth.get());
  expectSame("and gone");
  EXPECT_FALSE(isAsked());
}

TEST_F(PhDrawListTest, WhatIsHiddenIsLeftOut) {
  PhMatrix4f view = PhMatrix4f::Zero(); // 10 to each side, and 100 along z
  view(0, 0) = view(1, 1) = 0.1f;
  view(2, 2) = 0.01f;
  view(3, 3) = 1.0f;
  one->transform().setPosition(PhVector3f(0.0f, 0.0f, 20.0f));
  two->transform().setPosition(PhVector3f(0.0f, 0.0f, 10.0f));
  two->transform().setScale(PhVector3f(16.0f, 16.0f, 1.0f));
  PhDrawList3d::Wanted wanted;
  const auto solid = [&](float share) {
    Components all;
    for (const auto &each : list.solid(scene, wanted, view, share))
      all.push_back(each.component);
    return all;
  };
  // The largest first; `under` is a sixteen hundredth of the picture.
  EXPECT_EQ(solid(0.0f), (Components{&rendererOf(two), &rendererOf(one),
                                     &rendererOf(under)}));
  EXPECT_EQ(solid(0.02f), (Components{&rendererOf(two)}));
  plain->transparent = true;
  EXPECT_TRUE(solid(0.0f).empty());
  plain->transparent = false;
  plain->setAlphaCutoff(0.5f);
  EXPECT_TRUE(solid(0.0f).empty()) << "it has holes";
  plain->setAlphaCutoff(0.0f);
  plain->bends = true;
  EXPECT_TRUE(solid(0.0f).empty());
  plain->bends = false;

  PhViewOccluders occluders(view, 640.0f, 360.0f);
  const auto &wall = *shared->mesh();
  occluders.add(wall.vertices(),
                {reinterpret_cast<const uint32_t *>(wall.indexData().data()),
                 wall.indexCount()},
                two->worldMatrix(), PhViewOccluders::Faces::Both);
  occluders.draw();
  wanted.occluders = &occluders;
  const auto all = [](const PhComponent3d &) { return true; };
  const auto drawn = [&] {
    return taken(list.inPass(scene, PhRender3dPass::Opaque, wanted), all);
  };
  EXPECT_EQ(drawn(), (Components{&rendererOf(two)}));
  EXPECT_EQ(taken(list.inDepth(scene, wanted), all), drawn());
  one->transform().setPosition(PhVector3f(9.0f, 0.0f, 20.0f));
  EXPECT_EQ(drawn().size(), 3u);
  // It may go anywhere.
  one->transform().setPosition(PhVector3f(0.0f, 0.0f, 20.0f));
  plain->bends = true;
  EXPECT_EQ(drawn().size(), 3u);
}

// Small ones are left out by a rough guess, which none is lost by.
TEST_F(PhDrawListTest, WhatIsLargeEnoughIsAllThere) {
  PhMatrix4f view = PhMatrix4f::Zero(); // through an eye that looks along z
  view(0, 0) = 1.0f;
  view(1, 1) = 1.8f;
  view(2, 2) = 1.0f;
  view(2, 3) = -0.1f;
  view(3, 2) = 1.0f;
  for (int i = 0; i < 300; ++i) {
    const auto at = [&](int by, int of) {
      return static_cast<float>(i * by % of) - static_cast<float>(of / 2);
    };
    PhNode3d *node = put(group, shared);
    node->transform().setPosition({at(7, 23), at(11, 17), at(5, 31) + 12.0f});
    node->transform().setScale({1.0f + 0.1f * static_cast<float>(i % 13),
                                0.2f + 0.3f * static_cast<float>(i % 7), 1.0f});
  }
  const auto all = list.solid(scene, {}, view, 0.0f);
  EXPECT_GT(all.size(), 300u);
  for (const float share : {0.001f, 0.01f, 0.02f, 0.1f, 0.5f}) {
    SCOPED_TRACE(share);
    Components wanted, found;
    for (const auto &each : all)
      if (each.share >= share)
        wanted.push_back(each.component);
    for (const auto &each : list.solid(scene, {}, view, share))
      found.push_back(each.component);
    EXPECT_EQ(found, wanted);
    EXPECT_LT(found.size(), all.size());
    EXPECT_GT(found.size(), 0u);
  }
}

TEST_F(PhDrawListTest, WhatIsNearerComesFirstToHideTheRest) {
  PhVector3f eye(10.0f, 0.0f, 0.0f);
  PhDrawList3d::Wanted wanted;
  const auto drawn = [&] {
    return taken(list.inPass(scene, PhRender3dPass::Opaque, wanted),
                 [](const PhComponent3d &) { return true; });
  };
  auto *const first = &rendererOf(one), *const second = &rendererOf(two),
              *const third = &rendererOf(under);
  const Components inOrder{first, third, second};
  EXPECT_EQ(drawn(), inOrder) << "as in the scene";
  wanted.eye = &eye;
  EXPECT_EQ(drawn(), inOrder) << "from there, but in any order";
  wanted.nearestFirst = true;
  EXPECT_EQ(drawn(), (Components{third, first, second}));
  eye = PhVector3f(-40.0f, 0.0f, 0.0f);
  EXPECT_EQ(drawn(), (Components{second, first, third}));
  // By the nearest place of each, not by its middle.
  two->transform().setScale(PhVector3f(1.0f, 200.0f, 1.0f));
  two->transform().setPosition(PhVector3f(5.0f, 100.0f, 0.0f));
  eye = PhVector3f(5.0f, 0.0f, 0.0f);
  EXPECT_EQ(drawn(), (Components{second, third, first}));
  // Those as near as each other as in the scene.
  two->transform().setScale(PhVector3f(1.0f, 1.0f, 1.0f));
  two->transform().setPosition(one->transform().position());
  EXPECT_EQ(drawn(), (Components{third, first, second}));
  // There is no telling where what is asked itself is.
  two->addComponent(std::make_shared<PhMeshSmoothComponent3d>());
  EXPECT_EQ(drawn().front(), second);
}
TEST_F(PhDrawListTest, AShadowIsAnotherOnlyWhereSomethingIs) {
  const auto before = signatures();
  ASSERT_EQ(before.size(), 3u);
  EXPECT_EQ(signatures(), before);
  one->transform().setPosition(PhVector3f(2.0f, 0.0f, 0.0f));
  auto now = signatures();
  EXPECT_NE(now[&rendererOf(one)], before.at(&rendererOf(one)));
  EXPECT_NE(now[&rendererOf(under)], before.at(&rendererOf(under)));
  EXPECT_EQ(now[&rendererOf(two)], before.at(&rendererOf(two)));
  const auto moved = now;
  own->setMesh(PhPrimitiveMesh3d::makeBoxGeometry(2.0f, 1.0f, 1.0f));
  now = signatures();
  EXPECT_NE(now[&rendererOf(under)], moved.at(&rendererOf(under)));
  EXPECT_EQ(now[&rendererOf(one)], moved.at(&rendererOf(one)));
}

TEST_F(PhDrawListTest, AStepAsksAllInOrder) {
  std::vector<std::string> told;
  const auto stepper = [&](PhNode3d *on, const char *name) {
    auto made = std::make_shared<Stepper>(told, name);
    on->addComponent(made);
    return made;
  };
  const auto a = stepper(group, "a");
  const auto b = stepper(one, "b");
  const auto c = stepper(under, "c");
  const auto d = stepper(two, "d");
  using Told = std::vector<std::string>;

  scene.updateContent();
  EXPECT_EQ(told, (Told{"-d", "-c", "-b", "-a", "a", "b", "c", "d", "+a", "+b",
                        "+c", "+d"}));
  EXPECT_GT(plain->updates, 0);
  EXPECT_FALSE(scene.hasLiveContent());
  plain->live = true;
  EXPECT_TRUE(scene.hasLiveContent());

  // One takes away what comes next, and another comes further on.
  told.clear();
  a->act = [&] {
    group->takeChild(one);
    stepper(two, "e");
    a->act = nullptr;
  };
  scene.updateContent();
  EXPECT_EQ(told,
            (Told{"-d", "-c", "-b", "-a", "a", "d", "e", "+a", "+d", "+e"}));

  told.clear();
  d->act = [&] { two->setActive(false); };
  scene.updateContent();
  EXPECT_EQ(told, (Told{"-e", "-d", "-a", "a", "d", "+a"}));
}

TEST_F(PhDrawListTest, AStepAsksOnlyWhatDoesSomething) {
  using Step = PhDrawList3d::Step;
  const auto steps = [&] { return *list.steps(scene); };
  auto light = std::make_shared<PhLightComponent3d>();
  group->addComponent(light);
  EXPECT_TRUE(steps().empty());
  EXPECT_EQ(list.gizmos(scene).size(), 1u);

  auto player = std::make_shared<PhMediaPlayerComponent3d>();
  one->addComponent(player);
  auto look = std::make_shared<PhLookAtComponent3d>();
  two->addComponent(look);
  std::vector<std::string> told;
  auto unknown = std::make_shared<Stepper>(told, "a"); // nobody registered it
  two->addComponent(unknown);
  ASSERT_EQ(steps().size(), 3u);
  const Step plays = steps()[0], looks = steps()[1], any = steps()[2];
  EXPECT_EQ(plays.component, player.get());
  EXPECT_TRUE(plays.updatesContent && plays.mayBeLive);
  EXPECT_FALSE(plays.peelsPose || plays.isLate);
  EXPECT_EQ(looks.component, look.get());
  EXPECT_TRUE(looks.peelsPose);
  EXPECT_FALSE(looks.isLate);
  EXPECT_EQ(any.component, unknown.get());
  EXPECT_TRUE(any.peelsPose && any.updatesContent && any.mayBeLive &&
              any.isLate);

  // One given a script may do anything, and is as it was without.
  light->setScript(std::make_unique<Idle>());
  ASSERT_EQ(steps().size(), 4u);
  EXPECT_EQ(steps()[0].component, light.get());
  EXPECT_TRUE(steps()[0].updatesContent);
  light->setScript(nullptr);
  EXPECT_EQ(steps().size(), 3u);
  group->setScript(std::make_unique<Idle>());
  ASSERT_EQ(steps().size(), 4u);
  EXPECT_EQ(steps()[0].object, group);
  EXPECT_EQ(steps()[0].component, nullptr);
  EXPECT_TRUE(steps()[0].updatesContent);
  group->setScript(nullptr);
  EXPECT_EQ(steps().size(), 3u);
}

// Only what has moved counts, not what was merely set or changed otherwise.
TEST_F(PhDrawListTest, ItTellsWhetherAnythingMoved) {
  uint64_t last = scene.moves();
  const auto hasMoved = [&] {
    return std::exchange(last, scene.moves()) != last;
  };
  EXPECT_FALSE(hasMoved());
  under->transform().setPosition({2.0f, 1.0f, 0.0f});
  EXPECT_TRUE(hasMoved());
  EXPECT_FALSE(hasMoved());
  group->transform().setScale({1.0f, 2.0f, 1.0f});
  EXPECT_TRUE(hasMoved());

  under->transform().setPosition({2.0f, 1.0f, 0.0f});
  one->setName("Another");
  rendererOf(two).setCastShadows(false);
  EXPECT_FALSE(hasMoved());
  // Without a mesh as well: a light does for all that it lights.
  auto *lamp = scene.rootNode()->createChild("Lamp");
  lamp->addComponent(std::make_shared<PhLightComponent3d>());
  scene.moves();
  hasMoved();
  lamp->transform().setPosition({0.0f, 4.0f, 0.0f});
  EXPECT_TRUE(hasMoved());
}
