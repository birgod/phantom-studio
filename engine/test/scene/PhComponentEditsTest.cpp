#include <PhEngine.hpp>
#include <command/PhCommandServer.hpp>
#include <command/component/PhAddComponentByTypeCommand.hpp>
#include <command/component/PhAddComponentCommand.hpp>
#include <command/component/PhComponentValuesCommand.hpp>
#include <command/component/PhMoveComponentCommand.hpp>
#include <command/component/PhRemoveComponentCommand.hpp>
#include <command/property/PhPropertyEditSession.hpp>
#include <reflection/PhReflection.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/3d/PhPbrMaterial3dResource.hpp>
#include <resource/3d/PhPrimitiveMeshResources.hpp>
#include <resource/PhResourceServer.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhTubeComponent3d.hpp>
#include <scene/PhComponentClipboard.hpp>
#include <scene/PhComponentEdits.hpp>
#include <scene/PhObjectPreset.hpp>
#include <scene/PhPropertyClipboard.hpp>
#include <scene/PhSceneEdits.hpp>
#include <scene/PhSceneMeta.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhLayerComponent.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhSwitcherLayerComponent.hpp>

#include <memory>
#include <vector>

#include <gtest/gtest.h>

// What the property panel's component cards do -- reorder, reset, copy and
// paste, the enabled and lock switches -- checked on the engine side, where
// every one of them lands.
namespace {

struct Lights {
  PhScene3d scene;
  PhCommandServer commands;
  PhNode3d *node = scene.createNode("Lamp");
  std::vector<PhLightComponent3d *> lights;

  explicit Lights(int count = 3) {
    for (int i = 0; i < count; ++i) {
      auto light = std::make_shared<PhLightComponent3d>();
      light->setIntensity(static_cast<float>(i + 1));
      lights.push_back(light.get());
      node->addComponent(light);
    }
  }
  std::vector<float> order() const {
    std::vector<float> out;
    for (auto *c : node->allComponents())
      out.push_back(static_cast<PhLightComponent3d *>(c)->intensity());
    return out;
  }
};

class Probe2d : public PhLayerComponent {
public:
  std::vector<bool> activity;
  void onActiveInHierarchyChanged(bool active) override {
    activity.push_back(active);
  }
};

} // namespace

TEST(PhComponentEditsTest, MovingReordersInOneStepAndUndoes) {
  Lights t;
  t.commands.execute(std::make_unique<PhMoveComponentCommand>(t.node, 0, 2));
  EXPECT_EQ(t.order(), (std::vector<float>{2, 3, 1}));
  EXPECT_EQ(t.node->getComponentIndex(t.lights[0]), 2u);
  EXPECT_EQ(t.lights[0]->node(), t.node) << "never detached";
  // The by-type lookup follows the node's order.
  EXPECT_EQ(t.node->getComponent<PhLightComponent3d>(), t.lights[1]);

  t.commands.undo();
  EXPECT_EQ(t.order(), (std::vector<float>{1, 2, 3}));
  EXPECT_EQ(t.node->getComponent<PhLightComponent3d>(), t.lights[0]);
}

TEST(PhComponentEditsTest, ANewOneBringsWhatItIsDrawnWithInOneStep) {
  PhScene3d scene;
  PhCommandServer commands;
  PhNode3d *node = scene.createNode("Tube");
  const auto add = [&](const char *type) {
    commands.execute(std::make_unique<PhAddComponentByTypeCommand>(node, type));
  };
  add("TubeComponent3d");
  ASSERT_EQ(node->componentCount(), 3u);
  EXPECT_TRUE(node->getComponent<PhTubeComponent3d>());
  auto *mesh = node->getComponent<PhMeshComponent3d>();
  auto *renderer = node->getComponent<PhMeshRendererComponent3d>();
  EXPECT_TRUE(mesh);
  EXPECT_TRUE(renderer) << "the mesh's own companion";

  commands.undo();
  EXPECT_EQ(node->componentCount(), 0u);
  commands.redo();
  ASSERT_EQ(node->componentCount(), 3u);
  EXPECT_EQ(node->getComponent<PhMeshComponent3d>(), mesh) << "the same ones";
  EXPECT_EQ(node->getComponent<PhMeshRendererComponent3d>(), renderer);
  commands.undo();

  // Those that are there stay, whatever becomes of the new one.
  add("MeshRendererComponent3d");
  renderer = node->getComponent<PhMeshRendererComponent3d>();
  add("TubeComponent3d");
  EXPECT_EQ(node->componentCount(), 3u);
  EXPECT_EQ(node->getComponent<PhMeshRendererComponent3d>(), renderer);
  commands.undo();
  EXPECT_EQ(node->componentCount(), 1u);
  EXPECT_EQ(node->getComponent<PhMeshRendererComponent3d>(), renderer);

  // One that is moved or pasted comes alone.
  PhNode3d *other = scene.createNode("Other");
  commands.execute(std::make_unique<PhAddComponentCommand>(
      other, std::make_shared<PhMeshComponent3d>()));
  EXPECT_EQ(other->componentCount(), 1u);
}

// Of a renderer without a material only the shadow is seen, so one somebody
// makes has the plain one -- and one that code, a file or a copy makes has
// what it is given.
TEST(PhComponentEditsTest, ANewRendererStartsWithThePlainMaterial) {
  auto &engine = PhEngine::instance();
  if (!engine.findSubsystem<PhResourceServer>())
    engine.registerSubsystem(std::make_unique<PhResourceServer>());
  const auto plain = PhPbrMaterial3dResource::plain();
  ASSERT_TRUE(plain);
  EXPECT_EQ(PhPbrMaterial3dResource::plain(), plain) << "there is one";
  EXPECT_EQ(plain->name(), "Plain");
  using Materials = std::vector<std::shared_ptr<PhMaterial3dResource>>;
  const auto materialsOf = [](const PhNode3d &node) {
    auto *renderer = node.getComponent<PhMeshRendererComponent3d>();
    return renderer ? renderer->materials() : Materials{nullptr};
  };

  PhScene3d scene;
  PhCommandServer commands;
  PhNode3d *node = scene.createNode("Tube");
  commands.execute(
      std::make_unique<PhAddComponentByTypeCommand>(node, "TubeComponent3d"));
  EXPECT_EQ(materialsOf(*node), Materials{plain});
  const auto made = phMakePresetNode<PhNode3d>("MeshComponent3d");
  ASSERT_TRUE(made);
  EXPECT_EQ(materialsOf(*made), Materials{plain}) << "New";

  // Emptied it is empty, also done again, copied and added to.
  auto *renderer = node->getComponent<PhMeshRendererComponent3d>();
  renderer->setMaterials({});
  commands.undo();
  commands.redo();
  EXPECT_TRUE(materialsOf(*node).empty());
  const auto copy =
      PhScene3dArchive::instantiateNode(PhScene3dArchive::saveNode(*node));
  ASSERT_TRUE(copy);
  EXPECT_TRUE(materialsOf(*copy).empty());
  PhNode3d *own = scene.createNode("Own");
  own->createComponent("MeshRendererComponent3d");
  EXPECT_TRUE(materialsOf(*own).empty()) << "made by code";
  commands.execute(
      std::make_unique<PhAddComponentByTypeCommand>(own, "TubeComponent3d"));
  EXPECT_TRUE(materialsOf(*own).empty()) << "not a new one";

  // Reset is back to a new one.
  commands.execute(std::make_unique<PhResetComponentCommand>(renderer));
  EXPECT_EQ(materialsOf(*node), Materials{plain});
  EXPECT_FALSE(PhResetComponentCommand(renderer).changesAnything());
}

// It is no file of the project's: the id alone has to find it, the next time
// the engine runs.
TEST(PhComponentEditsTest, ThePlainMaterialIsFoundAgainByASavedScene) {
  auto &engine = PhEngine::instance();
  if (!engine.findSubsystem<PhResourceServer>())
    engine.registerSubsystem(std::make_unique<PhResourceServer>());
  ASSERT_TRUE(PhPbrMaterial3dResource::plain());
  PhScene3d scene;
  PhCommandServer commands;
  commands.execute(std::make_unique<PhAddComponentByTypeCommand>(
      scene.createNode("Tube"), "TubeComponent3d"));
  const PhArchive saved = PhScene3dArchive::saveScene(scene);

  engine.getSubsystem<PhResourceServer>().destroyAll();
  const auto plain = PhPbrMaterial3dResource::plain();
  PhScene3d loaded;
  ASSERT_TRUE(PhScene3dArchive::loadScene(loaded, saved, nullptr, nullptr));
  auto *renderer =
      loaded.rootNode()->getComponentInChildren<PhMeshRendererComponent3d>();
  ASSERT_TRUE(renderer);
  ASSERT_EQ(renderer->materials().size(), 1u);
  EXPECT_EQ(renderer->materials().front(), plain);
}

TEST(PhComponentEditsTest, OneThatIsRefusedBringsNothing) {
  PhScene3d scene;
  PhCommandServer commands;
  PhNode3d *node = scene.createNode("Tube");
  node->addComponent(std::make_shared<PhTubeComponent3d>());
  // One to a node.
  commands.execute(
      std::make_unique<PhAddComponentByTypeCommand>(node, "TubeComponent3d"));
  EXPECT_EQ(node->componentCount(), 1u);
  commands.undo();
  EXPECT_EQ(node->componentCount(), 1u);
}

TEST(PhComponentEditsTest, UndoingARemovalPutsItBackWhereItWas) {
  Lights t;
  t.commands.execute(std::make_unique<PhRemoveComponentCommand>(t.node, 1));
  EXPECT_EQ(t.order(), (std::vector<float>{1, 3}));
  t.commands.undo();
  EXPECT_EQ(t.order(), (std::vector<float>{1, 2, 3}));
}

TEST(PhComponentEditsTest, ResetGoesBackToANewOnesValuesButKeepsItsSwitches) {
  Lights t(1);
  auto *light = t.lights[0];
  const float fresh = PhLightComponent3d().intensity();
  light->setIntensity(fresh + 4.0f);
  light->setRange(123.0f);
  light->setEnabled(false);

  auto reset = std::make_unique<PhResetComponentCommand>(light);
  ASSERT_TRUE(reset->changesAnything());
  t.commands.execute(std::move(reset));
  EXPECT_FLOAT_EQ(light->intensity(), fresh);
  EXPECT_NE(light->range(), 123.0f);
  EXPECT_FALSE(light->isEnabled()) << "enabled is the card's own switch";

  t.commands.undo();
  EXPECT_FLOAT_EQ(light->intensity(), fresh + 4.0f);
  EXPECT_FLOAT_EQ(light->range(), 123.0f);

  // Nothing to say for one that is already new.
  PhLightComponent3d pristine;
  EXPECT_FALSE(PhResetComponentCommand(&pristine).changesAnything());
}

TEST(PhComponentEditsTest, ALockedComponentIsNotReset) {
  Lights t(1);
  t.lights[0]->setIntensity(42.0f);
  t.lights[0]->setLocked(true);
  EXPECT_FALSE(PhResetComponentCommand(t.lights[0]).changesAnything());
  t.lights[0]->setLocked(false);
  t.node->setLocked(true);
  EXPECT_FALSE(PhResetComponentCommand(t.lights[0]).changesAnything())
      << "nor one on a locked node";
}

TEST(PhComponentEditsTest, ValuesPasteOntoTheSameTypeOnly) {
  Lights from(1);
  Lights to(1);
  from.lights[0]->setIntensity(7.5f);
  from.lights[0]->setName("Key");
  const std::string copy = phCopyComponent(*from.lights[0]);
  ASSERT_FALSE(copy.empty());

  auto paste =
      std::make_unique<PhPasteComponentValuesCommand>(to.lights[0], copy);
  ASSERT_TRUE(paste->changesAnything());
  to.commands.execute(std::move(paste));
  EXPECT_FLOAT_EQ(to.lights[0]->intensity(), 7.5f);
  EXPECT_NE(to.lights[0]->id(), from.lights[0]->id());
  EXPECT_NE(to.lights[0]->name(), "Key") << "its name is its own";
  to.commands.undo();
  EXPECT_FLOAT_EQ(to.lights[0]->intensity(), 1.0f);

  auto probe = std::make_shared<Probe2d>();
  EXPECT_FALSE(
      PhPasteComponentValuesCommand(probe.get(), copy).changesAnything());
}

TEST(PhComponentEditsTest, PastingAsNewMakesAnotherOne) {
  Lights from(1);
  from.lights[0]->setIntensity(9.0f);
  const std::string copy = phCopyComponent(*from.lights[0]);

  auto pasted = phPasteComponent(copy);
  auto *light = dynamic_cast<PhLightComponent3d *>(pasted.get());
  ASSERT_NE(light, nullptr);
  EXPECT_FLOAT_EQ(light->intensity(), 9.0f);
  EXPECT_NE(light->id(), from.lights[0]->id());
  EXPECT_EQ(phReadCopiedComponent(copy)->kind, "Component3d");
  PhLayer layer("Layer");
  EXPECT_FALSE(layer.acceptsComponent(*pasted))
      << "a 3D component does not go on a layer";
}

TEST(PhComponentEditsTest, AComponentCopyIsNotANodeCopy) {
  Lights t(1);
  const std::string component = phCopyComponent(*t.lights[0]);
  EXPECT_FALSE(phCanPasteSceneObjects(PhScene::SceneType::Scene3D, component));
  const std::vector<std::string> ids{t.node->id()};
  EXPECT_FALSE(phReadCopiedComponent(phCopySceneObjects(t.scene, ids)));
}

TEST(PhComponentEditsTest, ADisabled2dComponentStopsTakingPart) {
  PhSceneComposite scene;
  PhLayer *node = scene.rootLayer()->createChild("Node");
  auto first = std::make_shared<Probe2d>();
  auto second = std::make_shared<Probe2d>();
  node->addComponent(first);
  node->addComponent(second);
  EXPECT_EQ(node->getEnabledComponent<Probe2d>(), first.get());

  first->setEnabled(false);
  EXPECT_EQ(first->activity, (std::vector<bool>{false}))
      << "told, like a node going inactive";
  EXPECT_EQ(node->getEnabledComponent<Probe2d>(), second.get());

  node->setActive(false);
  first->setEnabled(true);
  EXPECT_EQ(first->activity, (std::vector<bool>{false}))
      << "still not taking part: its node is off";
  node->setActive(true);
  EXPECT_EQ(first->activity, (std::vector<bool>{false, true}));
}

TEST(PhComponentEditsTest, ADisabledSwitcherShowsEveryChild) {
  PhSceneComposite scene;
  PhLayer *node = scene.rootLayer()->createChild("Switcher");
  auto switcher = std::make_shared<PhSwitcherLayerComponent>();
  node->addComponent(switcher);
  PhLayer *a = node->createChild("A");
  PhLayer *b = node->createChild("B");
  switcher->setIndex(0);
  ASSERT_TRUE(a->isShown());
  ASSERT_FALSE(b->isShown());

  switcher->setEnabled(false);
  EXPECT_TRUE(b->isActiveInHierarchy());
  switcher->setEnabled(true);
  EXPECT_FALSE(b->isActiveInHierarchy());
}

TEST(PhComponentEditsTest, ARowsDefaultIsWhatANewOneHas) {
  Lights t(1);
  t.lights[0]->setIntensity(9.0f);
  EXPECT_FLOAT_EQ(phDefaultPropertyValue(*t.lights[0], "intensity").toReal(),
                  PhLightComponent3d().intensity());
  EXPECT_EQ(*phDefaultPropertyValue(*t.node, "scale").getAs<PhVector3f>(),
            PhVector3f(1.0f, 1.0f, 1.0f));
}

TEST(PhComponentEditsTest, APlainValueCopiesAsTextAndPastesFromText) {
  Lights t(2);
  t.lights[0]->setIntensity(7.5f);
  const std::string text = phCopyPropertyValue(*t.lights[0], "intensity");
  EXPECT_EQ(text, "7.5") << "a number pastes into any text field too";

  PhPropertyEditSession session;
  session.apply(&t.commands, t.lights[1], "intensity",
                phPastedPropertyValue(*t.lights[1], "intensity", text));
  EXPECT_FLOAT_EQ(t.lights[1]->intensity(), 7.5f);
  // Text the property cannot read leaves it alone.
  session.apply(&t.commands, t.lights[1], "intensity",
                phPastedPropertyValue(*t.lights[1], "intensity", "bright"));
  EXPECT_FLOAT_EQ(t.lights[1]->intensity(), 7.5f);
}

TEST(PhComponentEditsTest, AStructuredValueCopiesAsATable) {
  Lights t(2);
  const PhColor amber(1.0f, 0.5f, 0.25f, 1.0f);
  t.lights[0]->setColor(amber);
  const std::string text = phCopyPropertyValue(*t.lights[0], "color");
  ASSERT_NE(text.find("phantomProperties"), std::string::npos) << text;

  const PhVariant pasted = phPastedPropertyValue(*t.lights[1], "color", text);
  ASSERT_TRUE(pasted.isValid());
  EXPECT_EQ(*pasted.getAs<PhColor>(), amber);
  EXPECT_FALSE(phPastedPropertyValue(*t.lights[1], "color", "red").isValid())
      << "a colour is never read from loose text";
}

// An asset nothing opens here pastes as no value, not as none.
TEST(PhComponentEditsTest, AReferenceNothingAnswersToIsNotPasted) {
  PhMeshComponent3d from;
  PhMeshComponent3d to;
  std::string text;
  {
    auto mesh = std::make_shared<PhBoxMesh3dResource>();
    from.setMesh(mesh);
    text = phCopyProperties(from, std::vector<std::string>{"mesh"}, "mesh");
    ASSERT_NE(text.find(mesh->id()), std::string::npos) << text;
    from.setMesh(nullptr);
  }
  EXPECT_TRUE(phPastedProperties(to, text, "mesh").empty());
}

TEST(PhComponentEditsTest, ATransformCopiesFromNodeToNode) {
  PhScene3d scene;
  PhNode3d *from = scene.createNode("From");
  PhNode3d *to = scene.createNode("To");
  from->transform().setPosition(PhVector3f(1.0f, 2.0f, 3.0f));
  from->transform().setScale(PhVector3f(2.0f, 2.0f, 2.0f));
  const std::vector<std::string> names{"position", "rotation", "scale"};
  const std::string text = phCopyProperties(*from, names, "transform3d");
  EXPECT_TRUE(phIsPropertiesCopy(text, "transform3d"));
  EXPECT_FALSE(phIsPropertiesCopy(text, "transform2d"));

  const auto values = phPastedProperties(*to, text, "transform3d");
  ASSERT_EQ(values.size(), 3u);
  for (const auto &[name, value] : values)
    PhPropertyEditSession::applyDirect(to, name, value);
  EXPECT_EQ(to->transform().position(), PhVector3f(1.0f, 2.0f, 3.0f));
  EXPECT_EQ(to->transform().scale(), PhVector3f(2.0f, 2.0f, 2.0f));
}

TEST(PhComponentEditsTest, AComponentMovesToAnotherNodeInOneStep) {
  Lights t(2);
  PhNode3d *other = t.scene.createNode("Other");
  const std::string id = t.lights[1]->id();
  ASSERT_EQ(phComponentDropRefusal(t.scene, id, other->id(), false), "");

  EXPECT_EQ(phDropComponentOnNode(t.scene, &t.commands, id, other->id(), false),
            id)
      << "the same component, moved";
  EXPECT_EQ(t.lights[1]->node(), other);
  EXPECT_EQ(t.node->componentCount(), 1u);

  t.commands.undo();
  EXPECT_EQ(t.lights[1]->node(), t.node);
  EXPECT_EQ(t.node->getComponentIndex(t.lights[1]), 1u) << "back in its place";
  EXPECT_EQ(other->componentCount(), 0u);

  const std::string copy =
      phDropComponentOnNode(t.scene, &t.commands, id, other->id(), true);
  EXPECT_FALSE(copy.empty());
  EXPECT_NE(copy, id);
  EXPECT_EQ(t.node->componentCount(), 2u) << "a copy leaves the original";
  EXPECT_EQ(other->componentCount(), 1u);
}

TEST(PhComponentEditsTest, AComponentIsOnOneNodeAtATime) {
  // As the editor's gizmo goes from node to node: the one it was on may have
  // been taken out of the scene by an undo, and is destroyed later.
  Lights t(0);
  auto light = std::make_shared<PhLightComponent3d>();
  auto undone = std::make_unique<PhNode3d>("Undone");
  undone->addComponent(light);
  t.node->addComponent(light);
  EXPECT_EQ(undone->componentCount(), 0u);
  undone.reset();
  EXPECT_EQ(light->node(), t.node);

  t.node->addComponent(light);
  EXPECT_EQ(t.node->componentCount(), 1u) << "and not twice on one";
}

TEST(PhComponentEditsTest, AComponentDoesNotGoWhereItCannot) {
  PhScene3d scene;
  PhCommandServer commands;
  PhNode3d *a = scene.createNode("A");
  PhNode3d *b = scene.createNode("B");
  auto camera = std::make_shared<PhCameraComponent3d>();
  a->addComponent(camera);
  b->addComponent(std::make_shared<PhCameraComponent3d>());

  EXPECT_NE(phComponentDropRefusal(scene, camera->id(), b->id(), false), "")
      << "B already has the one camera it may have";
  EXPECT_NE(phComponentDropRefusal(scene, camera->id(), a->id(), false), "")
      << "already there";
  PhNode3d *c = scene.createNode("C");
  c->setLocked(true);
  EXPECT_NE(phComponentDropRefusal(scene, camera->id(), c->id(), false), "");
  c->setLocked(false);
  camera->setLocked(true);
  EXPECT_NE(phComponentDropRefusal(scene, camera->id(), c->id(), false), "")
      << "a locked component stays";
  EXPECT_EQ(phComponentDropRefusal(scene, camera->id(), c->id(), true), "")
      << "but can be copied";
  EXPECT_TRUE(
      phDropComponentOnNode(scene, &commands, camera->id(), b->id(), false)
          .empty());
  EXPECT_EQ(a->componentCount(), 1u);
}

TEST(PhComponentEditsTest, ATransformLockCoversTheTransformOnly) {
  Lights t(1);
  t.node->setTransformLocked(true);
  for (const char *name : {"position", "rotation", "scale", "position.x"})
    EXPECT_TRUE(t.node->isPropertyLocked(name)) << name;
  EXPECT_FALSE(t.node->isPropertyLocked("tag"));
  EXPECT_FALSE(t.node->isPropertyLocked("transformLocked"))
      << "it can always be switched back off";
  EXPECT_FALSE(t.lights[0]->isPropertyLocked("intensity"))
      << "the components stay editable";
  EXPECT_TRUE(t.node->isTransformLockedInHierarchy());

  PhNode3d *child = t.node->createChild("Child");
  EXPECT_FALSE(child->isPropertyLocked("position")) << "not inherited";

  t.node->setTransformLocked(false);
  t.node->setLocked(true);
  EXPECT_TRUE(t.node->isTransformLockedInHierarchy())
      << "the node's lock holds the transform too";
  EXPECT_TRUE(t.node->isPropertyLocked("transformLocked"));
  EXPECT_FALSE(t.node->isPropertyLocked("locked"));

  PhSceneComposite sceneComposite;
  PhLayer *layer = sceneComposite.rootLayer()->createChild("Layer");
  layer->setTransformLocked(true);
  EXPECT_TRUE(layer->isPropertyLocked("size"));
  EXPECT_FALSE(layer->isPropertyLocked("tag"));
}

TEST(PhComponentEditsTest, ATransformLockIsSaved) {
  PhScene3d scene;
  PhNode3d *node = scene.createNode("Held");
  node->setTransformLocked(true);
  std::unique_ptr<PhNode3d> copy(
      PhScene3dArchive::instantiateNode(PhScene3dArchive::saveNode(*node)));
  ASSERT_TRUE(copy);
  EXPECT_TRUE(copy->isTransformLocked());
}

// A component type that says it is only the editor's flags its instances so:
// the flag is what keeps them out of files, copies and the property panel
// (the type meta only keeps them off the Add Component list). The 2D gizmo
// once had only the meta, was saved, and came back doubled.
TEST(PhComponentEditsTest, EveryEditorOnlyComponentTypeFlagsItsInstances) {
  PhTypeInfo *base = PhTypeRegistry::getType<PhComponent>();
  ASSERT_TRUE(base);
  int checked = 0;
  for (PhTypeInfo *type : PhTypeRegistry::getAllDerivedTypes(base)) {
    if (!type->meta(PhMeta::EditorOnly) || type->constructorCount() == 0)
      continue;
    const PhVariant made = type->create();
    auto object = made.objectRef();
    ASSERT_TRUE(object) << type->name();
    auto *component =
        static_cast<PhComponent *>(type->castTo(object.get(), base));
    ASSERT_TRUE(component) << type->name();
    EXPECT_TRUE(component->hasFlag(PhComponentFlag::EditorOnly))
        << type->name();
    ++checked;
  }
  EXPECT_GE(checked, 5);
}
