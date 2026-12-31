#include <PhEngine.hpp>
#include <core/PhPrimitiveMesh3d.hpp>
#include <reflection/PhReflection.hpp>
#include <resource/3d/PhMesh3dResource.hpp>
#include <resource/3d/PhUnlitMaterial3dResource.hpp>
#include <scene/3d/PhDrawList3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshModifierComponents3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhVisibleRangeComponent3d.hpp>
#include <scene/PhSceneObjectDirectory.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhTreeChanges.hpp>
#include <scene/PhTreeRoster.hpp>

#include <algorithm>
#include <chrono>
#include <memory>
#include <random>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

// What is kept of a scene's nodes (what it draws, its directory, those of a
// kind) is, whatever came and went, what looking at all of them again says.
namespace {

class PhTreeChangesTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    PhEngineConfig config;
    config.display = PhEngineDisplay::Off;
    config.gpu = PhEngineGpu::Off;
    ASSERT_TRUE(PhEngine::instance().initialize(config));
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  size_t random(size_t below) { return numbers() % below; }
  float somewhere() { return static_cast<float>(random(400)) * 0.1f - 20.0f; }

  void SetUp() override {
    for (int i = 0; i < 3; ++i) {
      auto mesh = std::make_shared<PhMesh3dResource>();
      const float size = 0.5f + static_cast<float>(i);
      mesh->setMesh(PhPrimitiveMesh3d::makeBoxGeometry(size, size, size));
      meshes.push_back(std::move(mesh));
      materials.push_back(std::make_shared<PhUnlitMaterial3dResource>());
    }
    for (int i = 0; i < 60; ++i)
      put();
    scene.load();
  }

  // All nodes but the root, in document order.
  std::vector<PhNode3d *> all() {
    std::vector<PhNode3d *> nodes;
    for (PhObject *object : scene.collectObjects())
      if (auto *node = dynamic_cast<PhNode3d *>(object))
        nodes.push_back(node);
    return nodes;
  }
  PhNode3d *any() {
    const auto nodes = all();
    return nodes.empty() ? scene.rootNode() : nodes[random(nodes.size())];
  }
  PhNode3d *anyParent() { return random(3) ? any() : scene.rootNode(); }

  void dress(PhNode3d &node) {
    if (random(4)) {
      auto shape = std::make_shared<PhMeshComponent3d>();
      shape->setMesh(meshes[random(meshes.size())]);
      node.addComponent(shape);
      auto renderer = std::make_shared<PhMeshRendererComponent3d>();
      renderer->setMaterialAt(0, materials[random(materials.size())]);
      node.addComponent(renderer);
    }
    if (random(6) == 0)
      node.addComponent(std::make_shared<PhLightComponent3d>());
    if (random(8) == 0) {
      auto range = std::make_shared<PhVisibleRangeComponent3d>();
      range->setTo(5.0f + static_cast<float>(random(20)));
      node.addComponent(range);
    }
    if (random(8) == 0)
      node.addComponent(std::make_shared<PhMeshSmoothComponent3d>());
    node.transform().setPosition(
        PhVector3f(somewhere(), somewhere(), somewhere()));
  }
  // A node with some under it, dressed before it comes or after.
  void put() {
    auto made = std::make_unique<PhNode3d>("N" + std::to_string(++count));
    PhNode3d *node = made.get();
    PhNode3d *parent = anyParent();
    const bool isBefore = random(2);
    if (!isBefore)
      parent->insertChild(std::move(made), random(parent->childCount() + 1));
    dress(*node);
    for (size_t i = random(3); i-- > 0;)
      dress(*node->createChild("C" + std::to_string(++count)));
    if (isBefore)
      parent->insertChild(std::move(made), random(parent->childCount() + 1));
  }

  std::string change() {
    PhNode3d *node = any();
    if (!node->parent())
      return put(), "one comes";
    PhComponent3d *component =
        node->componentCount()
            ? node->getComponentAt(random(node->componentCount()))
            : nullptr;
    switch (random(17)) {
    case 0:
    case 1:
      return put(), "one comes";
    case 2: // now, or once the step is over
      if (random(2))
        scene.removeNodeSafe(node);
      else
        (void)node->parent()->takeChild(node);
      return "one goes";
    case 3: {
      PhNode3d *to = anyParent();
      for (PhNode3d *each = to; each; each = each->parent())
        if (each == node)
          return "nothing";
      node->moveTo(*to, random(to->childCount() + 1));
      return "one moves to another";
    }
    case 4:
      node->moveTo(*node->parent(), random(node->parent()->childCount() + 1));
      return "one moves among its siblings";
    case 5:
      node->setActive(!node->isActive());
      return "one is switched";
    case 6:
      if (component)
        component->setEnabled(!component->isEnabled());
      return "a component is switched";
    case 7:
      if (component)
        node->removeComponent(component);
      return "a component goes";
    case 8:
      dress(*node);
      return "components come";
    case 9:
      if (component)
        node->moveComponent(component, random(node->componentCount()));
      return "a component moves";
    case 10:
      node->setLayer(static_cast<uint32_t>(random(3)));
      return "another layer";
    case 11:
      node->setFlag(PhNodeFlag::EditorOnly,
                    !node->hasFlag(PhNodeFlag::EditorOnly));
      return "only for the editor";
    case 12:
      node->setLocked(!node->isLocked());
      return "locked";
    case 13:
      if (auto *shape = node->getComponent<PhMeshComponent3d>())
        shape->setMesh(random(4) ? meshes[random(meshes.size())]
                                 : std::shared_ptr<PhMesh3dResource>());
      return "another mesh";
    case 14:
      meshes[random(meshes.size())]->setMesh(PhPrimitiveMesh3d::makeBoxGeometry(
          0.5f + static_cast<float>(random(5)), 1.0f, 1.0f));
      return "a mesh is another";
    case 15: { // taken out, and put in again as it was
      PhNode3d *parent = node->parent();
      size_t at = 0;
      while (parent->getChild(at) != node)
        ++at;
      auto taken = parent->takeChild(node);
      parent->insertChild(std::move(taken), at);
      return "one goes and comes again";
    }
    default:
      node->transform().setPosition(
          PhVector3f(somewhere(), somewhere(), somewhere()));
      return "one moves about";
    }
  }

  // --- What is kept, against what is made anew ------------------------------

  template <typename T, typename Of>
  static std::vector<const void *> pointersOf(const std::vector<T> &all,
                                              const Of &of) {
    std::vector<const void *> pointers;
    for (const T &each : all)
      pointers.push_back(of(each));
    return pointers;
  }

  void expectSameList() {
    PhDrawList3d anew;
    const PhVector3f eye(1.0f, 2.0f, 3.0f);
    for (const uint32_t layers : {~0u, 1u})
      for (const PhVector3f *from :
           {static_cast<const PhVector3f *>(nullptr), &eye}) {
        const PhDrawList3d::Wanted wanted{
            .editor = layers == 1u, .layers = layers, .eye = from};
        const auto shown = list.inPass(scene, PhRender3dPass::Opaque, wanted);
        const auto other = anew.inPass(scene, PhRender3dPass::Opaque, wanted);
        ASSERT_EQ(shown.size(), other.size());
        for (size_t i = 0; i < shown.size(); ++i) {
          ASSERT_EQ(shown[i].component, other[i].component);
          ASSERT_EQ(shown[i].isAsked, other[i].isAsked);
          ASSERT_EQ(shown[i].mesh.mesh, other[i].mesh.mesh);
          ASSERT_EQ(shown[i].mesh.layers, other[i].mesh.layers);
          ASSERT_EQ(shown[i].mesh.material, other[i].mesh.material);
          ASSERT_EQ(shown[i].mesh.world.toEigen(),
                    other[i].mesh.world.toEigen());
        }
      }
    const auto casters = list.casters(scene, false, {&eye, 1});
    const auto others = anew.casters(scene, false, {&eye, 1});
    ASSERT_EQ(casters.size(), others.size());
    for (size_t i = 0; i < casters.size(); ++i) {
      ASSERT_EQ(casters[i].component, others[i].component);
      ASSERT_EQ(casters[i].signature, others[i].signature);
      ASSERT_EQ(casters[i].triangles, others[i].triangles);
    }
    const auto steps = list.steps(scene), otherSteps = anew.steps(scene);
    ASSERT_EQ(steps->size(), otherSteps->size());
    for (size_t i = 0; i < steps->size(); ++i) {
      ASSERT_EQ((*steps)[i].object, (*otherSteps)[i].object);
      ASSERT_EQ((*steps)[i].component, (*otherSteps)[i].component);
      ASSERT_EQ((*steps)[i].updatesContent, (*otherSteps)[i].updatesContent);
      ASSERT_EQ((*steps)[i].mayBeLive, (*otherSteps)[i].mayBeLive);
    }
    ASSERT_EQ(list.gizmos(scene, &eye), anew.gizmos(scene, &eye));
    ASSERT_EQ(list.materials(scene), anew.materials(scene));
    for (int i = 0; i < 12; ++i) {
      const PhVector3f at(somewhere(), somewhere(), somewhere());
      const PhVector3f to =
          PhVector3f(PhVector3f(somewhere(), somewhere(), 0.1f) - at)
              .normalized();
      ASSERT_EQ(list.along(scene, at, to), anew.along(scene, at, to));
      ASSERT_EQ(list.along(scene, at, to, &eye, true),
                anew.along(scene, at, to, &eye, true));
      for (const bool onlyNearest : {true, false}) {
        const PhDrawList3d::Search search{
            .from = at, .distance = 9.0f, .onlyNearest = onlyNearest};
        const auto found = list.nearby(scene, search);
        const auto other = anew.nearby(scene, search);
        const auto nodeOf = [](const PhDrawList3d::Nearby &each) {
          return each.node;
        };
        ASSERT_EQ(pointersOf(found, nodeOf), pointersOf(other, nodeOf));
      }
    }
  }

  void expectSameDirectory() { expectSameAsAnew(describer.describe(scene)); }
  void expectSameAsAnew(const PhSceneObjectDirectory &now) {
    const PhSceneObjectDirectory anew = buildSceneObjectDirectory(scene);
    ASSERT_EQ(now.objects.size(), anew.objects.size());
    const auto childrenOf = [](const PhSceneObjectDirectory &directory,
                               const std::string &id) {
      std::vector<std::string> ids;
      for (const auto kind :
           {PhSceneObjectKind::Node, PhSceneObjectKind::Component})
        for (const auto *each : directory.childObjects(id, kind, true))
          ids.push_back(each->id);
      return ids;
    };
    size_t at = 0;
    for (const PhSceneObjectDirectoryEntry &one : now.objects) {
      const PhSceneObjectDirectoryEntry &other = anew.objects[at];
      ASSERT_EQ(&one, &now.objects[at++]);
      ASSERT_EQ(one.id, other.id);
      ASSERT_EQ(one.parentId, other.parentId);
      ASSERT_EQ(one.name, other.name);
      ASSERT_EQ(one.siblingIndex, other.siblingIndex) << one.name;
      ASSERT_EQ(one.active, other.active) << one.name;
      ASSERT_EQ(one.lockedInHierarchy, other.lockedInHierarchy) << one.name;
      ASSERT_EQ(one.resourceReferences.size(), other.resourceReferences.size());
      for (const char *name : {"childCount", "componentCount", "flags",
                               "activeInHierarchy", "loaded"})
        if (const auto value = one.propertyValues.find(name);
            value != one.propertyValues.end())
          ASSERT_EQ(value->second.toString(),
                    other.propertyValues.at(name).toString())
              << one.name << "." << name;
      ASSERT_EQ(now.findObject(one.id), &one);
      ASSERT_EQ(childrenOf(now, one.id), childrenOf(anew, one.id));
    }
    ASSERT_EQ(childrenOf(now, scene.rootNode()->id()),
              childrenOf(anew, scene.rootNode()->id()));

    size_t ofAnyType = 0;
    for (const auto *one : now.oneOfEachType()) {
      std::vector<const PhSceneObjectDirectoryEntry *> all;
      for (const PhSceneObjectDirectoryEntry &entry : now.objects)
        if (entry.typeName == one->typeName)
          all.push_back(&entry);
      ASSERT_EQ(now.objectsOf(one->typeName), all) << one->typeName;
      ASSERT_EQ(all.front(), one);
      ofAnyType += all.size();
    }
    ASSERT_EQ(ofAnyType, now.objects.size());
    ASSERT_TRUE(now.objectsOf("NoSuchType").empty());
  }

  void expectSameRoster() {
    PhTreeRoster anew;
    const auto same = [&](const auto &one, const auto &other) {
      EXPECT_EQ(*one, *other);
    };
    same(roster.of<PhLightComponent3d, PhLightComponent3d>(scene),
         anew.of<PhLightComponent3d, PhLightComponent3d>(scene));
    same(roster.of<PhNode3d, PhNode3d>(scene),
         anew.of<PhNode3d, PhNode3d>(scene));
    const auto both =
        roster.of<PhComponent3d, PhMeshComponent3d, PhLightComponent3d>(scene);
    same(both,
         anew.of<PhComponent3d, PhMeshComponent3d, PhLightComponent3d>(scene));
    std::vector<PhNode3d *> nodes = all();
    EXPECT_EQ(*(roster.of<PhNode3d, PhNode3d>(scene)), nodes);
  }

  std::mt19937 numbers{5};
  int count = 0;
  std::vector<std::shared_ptr<PhMesh3dResource>> meshes;
  std::vector<std::shared_ptr<PhUnlitMaterial3dResource>> materials;
  PhScene3d scene;
  PhDrawList3d list;
  PhSceneObjectDescriber describer;
  PhTreeRoster roster;
};

} // namespace

TEST_F(PhTreeChangesTest, WhatIsKeptIsAsMadeAnew) {
  for (int round = 0; round < 500; ++round) {
    std::string what = "round " + std::to_string(round) + ": ";
    for (size_t i = 1 + random(round % 5 == 0 ? 12 : 2); i-- > 0;)
      what += change() + ", ";
    SCOPED_TRACE(what);
    expectSameList();
    if (round % 3 == 0) // and more at once
      expectSameDirectory();
    if (round % 2 == 0)
      expectSameRoster();
    if (random(4) == 0)
      scene.flushPendingDeletions();
    if (HasFatalFailure() || HasNonfatalFailure())
      return;
    // Neither ever smaller nor ever larger.
    while (all().size() < 60)
      put();
    while (all().size() > 200)
      (void)scene.rootNode()->takeChild(scene.rootNode()->getChild(0));
  }
}

namespace {

// No time at all: the few that are always looked at, and no more.
PhSceneObjectDescriber::Limit noTime(bool isRest = false) {
  return {.time = std::chrono::nanoseconds(0),
          .changesWait = true,
          .isRest = isRest};
}
float widthOf(const PhSceneObjectDirectoryEntry &entry) {
  return entry.propertyValues.at("width").toFloat();
}

// Tells nothing of what it shows.
class Silent : public PhComponent3d {
public:
  float width = 0.0f;
};
// Another of the kind, of which there are few.
class Rare : public Silent {};

PH_REGISTRATION {
  PhType<Silent>("DirectoryTestSilent")
      .base<PhComponent3d>()
      .property("width", &Silent::width);
  PhType<Rare>("DirectoryTestRare")
      .base<PhComponent3d>()
      .property(
          "width", [](const Rare &rare) { return rare.width; },
          [](Rare &rare, float width) { rare.width = width; });
}

} // namespace

// With no time for all of it, what came, went or moved is there all the same,
// and the values are after a while.
TEST_F(PhTreeChangesTest, ADirectoryThereIsNoTimeForCatchesUp) {
  for (int i = 0; i < 100; ++i)
    put();
  size_t late = 0;
  for (int round = 0; round < 200; ++round) {
    std::string what = "round " + std::to_string(round) + ": ";
    for (size_t i = 1 + random(round % 5 == 0 ? 150 : 3); i-- > 0;)
      what += change() + ", ";
    SCOPED_TRACE(what);
    PhSceneObjectDirectory now = describer.describe(scene, noTime());
    const PhSceneObjectDirectory anew = buildSceneObjectDirectory(scene);
    ASSERT_EQ(now.objects.size(), anew.objects.size());
    for (size_t at = 0; at < anew.objects.size(); ++at) {
      ASSERT_EQ(now.objects[at].id, anew.objects[at].id);
      ASSERT_EQ(now.objects[at].parentId, anew.objects[at].parentId);
      ASSERT_EQ(now.objects[at].siblingIndex, anew.objects[at].siblingIndex);
    }
    for (int turns = 0; describer.isBehind(); ++turns) {
      ASSERT_LT(turns, 40);
      now = describer.describe(scene, noTime(true));
      late += turns == 0;
    }
    expectSameAsAnew(now);
    if (HasFatalFailure() || HasNonfatalFailure())
      return;
    while (all().size() < 150)
      put();
    while (all().size() > 400)
      (void)scene.rootNode()->takeChild(scene.rootNode()->getChild(0));
  }
  EXPECT_GT(late, 20u);
}

TEST_F(PhTreeChangesTest, SilentValuesTakeTurnsButThoseThatAreRead) {
  std::vector<std::shared_ptr<Silent>> many;
  PhNode3d *crowd = scene.rootNode()->createChild("Crowd");
  for (int i = 0; i < 1000; ++i)
    crowd->addComponent(many.emplace_back(std::make_shared<Silent>()));
  auto rare = std::make_shared<Rare>();
  scene.rootNode()->createChild("Alone")->addComponent(rare);
  (void)describer.describe(scene, noTime());

  // Read, and from then on each time, with time or without.
  const std::string read = many[700]->id();
  (void)describer.describe(scene, noTime()).findObject(read);
  for (int i = 1; i <= 100; ++i) {
    for (const auto &each : many)
      each->width = static_cast<float>(i);
    rare->width = static_cast<float>(i);
    const PhSceneObjectDirectory now = describer.describe(scene, noTime());
    ASSERT_EQ(widthOf(*now.findObject(read)), static_cast<float>(i));
    // One of a few is not behind the many.
    ASSERT_EQ(widthOf(*now.findObject(rare->id())), static_cast<float>(i));
    // The others take turns with those of other kinds.
    size_t current = 0;
    for (const PhSceneObjectDirectoryEntry &entry : now.objects)
      if (entry.typeName == "DirectoryTestSilent") {
        ASSERT_GE(widthOf(entry), static_cast<float>(std::max(0, i - 80)));
        current += widthOf(entry) == static_cast<float>(i);
      }
    ASSERT_GT(current, 10u);
    ASSERT_LT(current, 200u);
  }

  // Once nothing happens, all of them.
  EXPECT_TRUE(describer.isBehind());
  while (describer.isBehind())
    (void)describer.describe(scene, noTime(true));
  for (const PhSceneObjectDirectoryEntry &entry :
       describer.describe(scene, noTime(true)).objects)
    if (entry.typeName == "DirectoryTestSilent")
      ASSERT_EQ(widthOf(entry), 100.0f);
}

// Of more than a few, what nobody reads is looked at now and then while the
// scene runs, however much time there is.
TEST_F(PhTreeChangesTest, SilentValuesThatNobodyReadsAreNoHurry) {
  std::vector<std::shared_ptr<Silent>> many;
  PhNode3d *crowd = scene.rootNode()->createChild("Crowd");
  for (int i = 0; i < 1000; ++i)
    crowd->addComponent(many.emplace_back(std::make_shared<Silent>()));
  PhSceneObjectDescriber::Limit limit{.time = std::chrono::hours(2),
                                      .changesWait = true,
                                      .apart = std::chrono::hours(1)};
  const std::string read = many[700]->id();
  (void)describer.describe(scene, limit).findObject(read);
  const auto lookedAt = [&](float width) {
    for (const auto &each : many)
      each->width = width;
    const PhSceneObjectDirectory now = describer.describe(scene, limit);
    EXPECT_EQ(widthOf(*now.findObject(read)), width);
    return std::ranges::count_if(
        now.objectsOf("DirectoryTestSilent"),
        [width](const auto *entry) { return widthOf(*entry) == width; });
  };
  for (int i = 1; i <= 20; ++i)
    EXPECT_LT(lookedAt(static_cast<float>(i)), 100);
  // Once that long ago, all of them.
  limit.apart = std::chrono::nanoseconds(0);
  EXPECT_EQ(lookedAt(500.0f), std::ssize(many));
  // One that does not run shows what it is.
  limit.apart = std::chrono::hours(1);
  EXPECT_LT(lookedAt(600.0f), 100);
  limit.changesWait = false;
  EXPECT_EQ(lookedAt(700.0f), std::ssize(many));
}

TEST(PhSceneObjectValuesTest, ReadAsAMap) {
  const PhSceneObjectValues none;
  EXPECT_TRUE(none.empty());
  EXPECT_EQ(none.find("a"), none.end());

  const PhSceneObjectValues values(PhSceneObjectValues::Map{
      {"b", PhVariant(2)}, {"a", PhVariant(1)}, {"without", PhVariant()}});
  EXPECT_EQ(values.size(), 2u);
  EXPECT_FALSE(values.contains("without"));
  EXPECT_EQ(values.find("without"), values.end());
  EXPECT_THROW((void)values.at("without"), std::out_of_range);
  EXPECT_EQ(values.at("b").toInt32(), 2);
  ASSERT_NE(values.find("a"), values.end());
  EXPECT_EQ(values.find("a")->second.toInt32(), 1);
  std::string names;
  for (const auto &[name, value] : values)
    names += name + value.toString();
  EXPECT_EQ(names, "a1b2");
  EXPECT_EQ(values.map().size(), 2u);
}

// A scene that stands still has the rest looked at in the steps after a change,
// and then no more.
TEST_F(PhTreeChangesTest, ASceneThatStandsStillCatchesUp) {
  auto still = std::make_shared<PhScene3d>();
  std::vector<std::shared_ptr<Silent>> many;
  PhNode3d *crowd = still->createNode("Crowd");
  for (int i = 0; i < 3000; ++i)
    crowd->addComponent(many.emplace_back(std::make_shared<Silent>()));
  still->load();
  PhSceneRuntime runtime(still);
  runtime.postTask([&](PhScene &) {
    for (const auto &each : many)
      each->width = 5.0f;
  });
  const auto current = [&] {
    size_t count = 0;
    for (const PhSceneObjectDirectoryEntry &entry :
         runtime.latestObjectDirectory()->objects)
      count +=
          entry.typeName == "DirectoryTestSilent" && widthOf(entry) == 5.0f;
    return count;
  };
  const auto step = [&] {
    runtime.update();
    std::this_thread::sleep_for(std::chrono::milliseconds(5));
  };
  step();
  const auto until =
      std::chrono::steady_clock::now() + std::chrono::seconds(20);
  while (current() < many.size() && std::chrono::steady_clock::now() < until)
    step();
  EXPECT_EQ(current(), many.size());
  for (int i = 0; i < 20; ++i)
    step();
  const auto last = runtime.latestObjectDirectory();
  for (int i = 0; i < 20; ++i)
    step();
  EXPECT_EQ(runtime.latestObjectDirectory(), last);
}

TEST_F(PhTreeChangesTest, OnlyWhatCameIsLookedAt) {
  // The entries of what stays are the ones from before.
  const PhSceneObjectDirectory before = describer.describe(scene);
  PhNode3d *last = scene.createNode("Last");
  dress(*last);
  const PhSceneObjectDirectory now = describer.describe(scene);
  ASSERT_GT(now.objects.size(), before.objects.size());
  size_t kept = 0;
  for (const PhSceneObjectDirectoryEntry &entry : before.objects)
    if (entry.typeName == "Node3d" || entry.typeName == "MeshComponent3d") {
      EXPECT_EQ(now.findObject(entry.id), &entry);
      ++kept;
    }
  EXPECT_GT(kept, 60u);
  EXPECT_NE(now.findObject(last->id()), nullptr);
}

TEST_F(PhTreeChangesTest, MoreThanIsKeptIsLookedAtAsAWhole) {
  expectSameList();
  expectSameDirectory();
  expectSameRoster();
  PhNode3d *node = scene.createNode("Busy");
  for (size_t i = 0; i <= PhTreeChanges::kKept; ++i)
    node->setActive(!node->isActive());
  scene.createNode("Another");
  expectSameList();
  expectSameDirectory();
  for (size_t i = 0; i <= PhTreeChanges::kKept; ++i)
    node->moveTo(*scene.rootNode(), i % 2);
  expectSameList();
  expectSameDirectory();
  expectSameRoster();
}

// One list goes from scene to scene.
TEST_F(PhTreeChangesTest, AnotherSceneIsLookedAtAnew) {
  expectSameList();
  EXPECT_FALSE((roster.of<PhNode3d, PhNode3d>(scene)->empty()));
  PhScene3d other;
  auto *only = other.createNode("Only");
  only->addComponent(std::make_shared<PhLightComponent3d>());
  EXPECT_EQ((*roster.of<PhNode3d, PhNode3d>(other)),
            std::vector<PhNode3d *>{only});
  EXPECT_EQ(list.gizmos(other).size(), 1u);
  EXPECT_EQ(describer.describe(other).objects.size(), 2u);
  expectSameList();
  expectSameDirectory();
  expectSameRoster();
}

TEST_F(PhTreeChangesTest, DocumentOrderIsKnown) {
  std::vector<PhObject *> objects = scene.collectObjects();
  for (size_t i = 0; i < objects.size(); i += 3)
    for (size_t j = 0; j < objects.size(); ++j)
      ASSERT_EQ(phIsBefore(*objects[i], *objects[j]), i < j);
}