#include "property/PhPropertyEdits.hpp"

#include "PhEditor.hpp"
#include "common/PhSelectionModel.hpp"
#include "property/PhPropertyModel.hpp"
#include "property/PhReflectedProperties.hpp"
#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <codec/PhCodecs.hpp>
#include <command/PhCommandServer.hpp>
#include <core/PhProviderServer.hpp>
#include <core/PhRef.hpp>
#include <expression/PhObjectExpressions.hpp>
#include <graph/PhChannels.hpp>
#include <graph/PhContainerNode.hpp>
#include <graph/PhGraphNode.hpp>
#include <graph/PhGraphPort.hpp>
#include <graph/PhGraphValue.hpp>
#include <graph/PhGroupNode.hpp>
#include <graph/nodes/device/PhRfidBlockNode.hpp>
#include <graph/nodes/graph/PhGraphInputNode.hpp>
#include <graph/nodes/text/PhLookupNode.hpp>
#include <graph/nodes/variables/PhCueListNode.hpp>
#include <graph/nodes/variables/PhMorphPresetsNode.hpp>
#include <graph/nodes/variables/PhSetVariableNode.hpp>
#include <os/PhFilePath.hpp>
#include <reflection/PhContainerInfo.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhReflection.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/3d/PhGraphMaterial3dResource.hpp>
#include <resource/3d/PhLitMaterial3dResource.hpp>
#include <resource/3d/PhPrimitiveMeshResources.hpp>
#include <resource/3d/PhSceneContainer3dResource.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/ai/PhAiModelResource.hpp>
#include <resource/animation/PhBlendSpaceResource.hpp>
#include <resource/calibration/PhProjectorCalibratorResource.hpp>
#include <resource/control/PhSnapshotsResource.hpp>
#include <resource/control/PhTableResource.hpp>
#include <resource/control/PhVariablesPresetResource.hpp>
#include <resource/control/PhVariablesResource.hpp>
#include <resource/device/PhControlDeviceResource.hpp>
#include <resource/device/PhWebCameraResource.hpp>
#include <resource/graph/PhLayerShaderResource.hpp>
#include <resource/graph/PhShaderGraphResource.hpp>
#include <resource/media/PhMovieResource.hpp>
#include <resource/particle/PhParticleResource.hpp>
#include <resource/texture/PhImageTextureResource.hpp>
#include <resource/vector/PhLottieResource.hpp>
#include <scene/3d/PhComponent3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/components/PhCameraComponent3d.hpp>
#include <scene/3d/components/PhLightComponent3d.hpp>
#include <scene/3d/components/PhMediaPlayerComponent3d.hpp>
#include <scene/3d/components/PhMeshComponent3d.hpp>
#include <scene/3d/components/PhMeshRendererComponent3d.hpp>
#include <scene/3d/components/PhModelComponent3d.hpp>
#include <scene/PhSceneObjectDirectory.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhSceneComposite.hpp>
#include <scene/composite/components/PhCanvasLayerComponent.hpp>
#include <scene/composite/components/PhCanvasSourceLayerComponent.hpp>
#include <scene/composite/components/PhGuideLayerComponent.hpp>
#include <scene/composite/components/PhLayoutLayerComponent.hpp>
#include <scene/composite/components/PhLottieLayerComponent.hpp>
#include <scene/composite/components/PhMediaPlayerLayerComponent.hpp>
#include <scene/composite/components/PhShaderGraphLayerComponent.hpp>
#include <scene/composite/components/PhWarpLayerComponent.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <scene/graph/nodes/scene/PhCallMethodNode.hpp>
#include <scene/graph/nodes/scene/PhSetPropertyNode.hpp>
#include <scripting/PhScriptHost.hpp>
#include <scripting/PhScriptMeta.hpp>
#include <scripting/PhScriptType.hpp>
#include <scripting/PhScriptingServer.hpp>
#include "PhFakeScriptLanguage.hpp"
#include "PhFakeShaderCompiler.hpp"
#include "PhTestScripts.hpp"

#include <QApplication>
#include <QCoreApplication>
#include <QElapsedTimer>
#include <QJSEngine>
#include <QMenu>
#include <algorithm>
#include <array>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <numbers>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::instance()), true);
} // namespace

// The panel's own edits, with no panel.
//
// A list numbers its rows and a map names them, and code that assumes the first
// is silently wrong on the second: a map's container has no pushBack, and
// calling one is not an error -- it simply does nothing. Every bug in this
// corner so far has had that shape, and every one of them was found by a person
// clicking a button rather than by anything here.
namespace {

// A controller with nothing behind it.
class PhPanelKnobs : public PhControlDeviceResource {
public:
  bool hasControl(const std::string &) const override { return true; }
  std::optional<double> controlValue(const std::string &) const override {
    return std::nullopt;
  }
  Moved lastMoved() const override { return moved; }
  Moved moved{"knob9", 5};
};

struct ConditionalRowsFixture {
  bool enabled = false;
  int mode = 0;
  std::string enabledValue = "enabled";
  std::string modeValue = "mode";
  std::string derivedValue = "derived";

  // The shape a condition takes when it is not already a property: the type
  // answers it, and the metadata only names the answer.
  bool ready() const { return enabled && mode > 0; }
};

bool hasProperty(const QVariantList &rows, const QString &name) {
  return std::any_of(rows.begin(), rows.end(), [&name](const QVariant &row) {
    return row.toMap().value("name").toString() == name;
  });
}

template <typename Player>
void expectMediaTransportRows(Player &player, bool visible,
                              bool sensorRow = false) {
  PhTypeInfo *type = PhTypeRegistry::getType<Player>();
  ASSERT_NE(type, nullptr);

  const std::array rows = {
      phReflectedPropertiesFor(&player, type),
      phReflectedPropertiesFor(describeSceneObject(player)),
  };
  constexpr std::array<const char *, 6> transportProperties = {
      "loop", "volume", "mute", "playing", "playOnStart", "duration"};
  // Never a row of its own -- it exists to be named by the six above.
  EXPECT_FALSE(hasProperty(rows.front(), "hasPositionedSource"));
  EXPECT_FALSE(hasProperty(rows.front(), "hasDeviceSource"));
  for (const QVariantList &rowSet : rows) {
    EXPECT_TRUE(hasProperty(rowSet, "source"));
    // Which of a device's sensors: only for a device.
    EXPECT_EQ(hasProperty(rowSet, "sensor"), sensorRow);
    for (const char *name : transportProperties)
      EXPECT_EQ(hasProperty(rowSet, name), visible) << name;
  }
}

// Publishing the directory is what a refresh reads, so a test for "did the
// refresh wait for it" needs the publish to be slow enough that not waiting is
// guaranteed to lose. Same device as PhOutlinerModelTest.
class SlowDirectorySceneComposite : public PhSceneComposite {
public:
  void delayNextDirectoryPublish() {
    _delayNextPublish.store(true, std::memory_order_release);
  }

  std::vector<PhObject *> collectObjects() const override {
    if (_delayNextPublish.exchange(false, std::memory_order_acq_rel))
      std::this_thread::sleep_for(std::chrono::milliseconds(150));
    return PhSceneComposite::collectObjects();
  }

private:
  mutable std::atomic<bool> _delayNextPublish{false};
};

// Tells how often it was stepped.
class PhTickingComponent3d : public PhComponent3d {
public:
  int64_t ticks() const { return _ticks; }
  void onUpdate(double) override { ++_ticks; }
  double position() const { return static_cast<double>(_ticks); }
  void setPosition(double at) { _ticks = static_cast<int64_t>(at); }

private:
  std::atomic<int64_t> _ticks{0};
};

// Runs the Qt event loop until `done` or the deadline: the model's refresh
// arrives through a queued connection.
bool pumpUntil(const std::function<bool()> &done, int timeoutMs = 4000) {
  QElapsedTimer timer;
  timer.start();
  while (timer.elapsed() < timeoutMs) {
    QCoreApplication::processEvents();
    if (done())
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(1));
  }
  QCoreApplication::processEvents();
  return done();
}

class PhPropertyEditsTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    server = PhEngine::instance().findSubsystem<PhScriptingServer>();
    ASSERT_NE(server, nullptr);
    language = std::make_shared<FakeLanguage>();
    server->registerLanguage(language);
  }

  void TearDown() override {
    PhScriptType::undefine("Holder");
    if (server)
      server->unregisterLanguage(language->name());
    language.reset();
  }

  // A component carrying one exported member of the given shape. The fake
  // language is the shortest way to a reflected type with a container on it.
  void declare(const char *members) {
    component = std::make_unique<PhComponent3d>();
    PhScriptHost::ensure(*component)
        .setScriptAsset(phTestScriptRef(
            std::string("class Holder : Component3d\n") + members, "fake"));
    ASSERT_TRUE(component->reloadScript())
        << PhScriptHost::ensure(*component).scriptDiagnostic();
  }

  // What the panel would draw the rows from.
  std::shared_ptr<std::vector<PhVariant>> list(const char *name) {
    return component->getProperty(name).getAs<std::vector<PhVariant>>();
  }
  std::shared_ptr<std::map<std::string, PhVariant>> map(const char *name) {
    return component->getProperty(name)
        .getAs<std::map<std::string, PhVariant>>();
  }

  // Apply an edit the way the runtime does: set the property it produced.
  void apply(std::optional<PhScenePropertyEdit> edit) {
    ASSERT_TRUE(edit.has_value()) << "the edit was refused";
    component->setProperty(edit->name, edit->value);
  }

  PhScriptingServer *server = nullptr;
  std::shared_ptr<FakeLanguage> language;
  std::unique_ptr<PhComponent3d> component;
};

QVariantMap rowNamed(const QVariantList &rows, const QString &name);

// A Transform card row of the panel's node: its value, and which of its
// channels the selection disagrees on.
QVariantMap transformRow(const PhPropertyModel &model, const QString &name) {
  return rowNamed(model.transformRows(), name);
}
QVariantMap transformValue(const PhPropertyModel &model, const QString &name) {
  return rowNamed(model.transformRows(), name).value("value").toMap();
}
bool channelMixed(const PhPropertyModel &model, const QString &name,
                  const QString &channel) {
  return rowNamed(model.transformRows(), name)
      .value("mixedChannels")
      .toMap()
      .value(channel)
      .toBool();
}

QVariantMap rowNamed(const QVariantList &rows, const QString &name) {
  for (const QVariant &row : rows)
    if (row.toMap().value("name").toString() == name)
      return row.toMap();
  return {};
}

// ⚠️ A reference to a scene object whose object says which ones fit (an
// PhMeta::OptionsMethod) is drawn as a reference field -- search, drop, reveal
// -- over exactly those, not over every object of every scene. Live and
// threaded inspection have to agree, so both are asked.
TEST_F(PhPropertyEditsTest,
       AnObjectChoiceIsAReferenceRowOverTheChoicesThatFit) {
  PhSceneComposite scene;
  // Two canvases of one name -- what a new scene starts with -- and a layer on
  // the first showing the second.
  auto *wall = scene.rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
  wall->setSize({3840.0f, 2160.0f});
  wall->addComponent(std::make_shared<PhCanvasLayerComponent>());
  auto *content =
      scene.rootLayer()->addChild(std::make_unique<PhLayer>("Canvas"));
  content->setSize({1920.0f, 1080.0f});
  content->addComponent(std::make_shared<PhCanvasLayerComponent>());
  auto *layer = wall->addChild(std::make_unique<PhLayer>("Layer"));
  auto source = std::make_shared<PhCanvasSourceLayerComponent>();
  auto *raw = source.get();
  layer->addComponent(std::move(source));
  raw->setSourceCanvas(content->id());

  PhTypeInfo *type = PhTypeRegistry::getType<PhCanvasSourceLayerComponent>();
  ASSERT_NE(type, nullptr);
  const std::array rowSets = {
      phReflectedPropertiesFor(raw, type),
      phReflectedPropertiesFor(describeSceneObject(*raw))};
  for (const QVariantList &rows : rowSets) {
    const QVariantMap row = rowNamed(rows, "sourceCanvas");
    EXPECT_EQ(row.value("typeName").toString(), "ref");
    EXPECT_EQ(row.value("value").toString(),
              QString::fromStdString(content->id()));
    EXPECT_EQ(row.value("valueName").toString(), "Canvas (1920x1080)")
        << "the chosen canvas is not shown by its label";
    const QVariantList ids = row.value("candidateIds").toList();
    EXPECT_TRUE(ids.contains(QString::fromStdString(content->id())));
    EXPECT_FALSE(ids.contains(QString::fromStdString(wall->id())))
        << "the layer's own canvas is offered";
    EXPECT_EQ(row.value("candidates").toList().size(), ids.size());
  }
}

// A camera field holds the camera component, and what the outliner drags is
// the node it is on. The drop resolves to the component -- and a node with no
// such choice on it is turned away.
TEST_F(PhPropertyEditsTest, ANodeDroppedOnAnObjectChoiceStandsForItsComponent) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);
  auto studio = std::make_shared<PhScene3d>();
  auto *cameraNode =
      studio->rootNode()->addChild(std::make_unique<PhNode3d>("Stage Cam"));
  auto camera = std::make_shared<PhCameraComponent3d>();
  const std::string cameraId = camera->id();
  cameraNode->addComponent(std::move(camera));
  auto *other =
      studio->rootNode()->addChild(std::make_unique<PhNode3d>("Prop"));
  ASSERT_TRUE(scenes->registerScene("scenes/drop.scene", studio));
  ASSERT_TRUE(scenes->loadScene(scenes->getSceneId("scenes/drop.scene")));

  const QStringList choices{QString::fromStdString(cameraId)};
  auto &editor = PhEditor::instance();
  const QString node = QString::fromStdString(cameraNode->id());
  EXPECT_EQ(
      editor.objectChoiceForDrop("scenes/drop.scene:node3d:" + node, choices),
      QString::fromStdString(cameraId))
      << "the camera's node did not stand for the camera";
  EXPECT_EQ(editor.objectChoiceForDrop(
                editor.makeObjectDrag(QString::fromStdString(cameraId),
                                      "CameraComponent3d", "", "Stage Cam"),
                choices),
            QString::fromStdString(cameraId));
  EXPECT_TRUE(editor
                  .objectChoiceForDrop("scenes/drop.scene:node3d:" +
                                           QString::fromStdString(other->id()),
                                       choices)
                  .isEmpty())
      << "a node with no camera on it was taken";

  scenes->unregisterScene("scenes/drop.scene");
}

TEST_F(PhPropertyEditsTest, AddingToAListAppendsAnElementOfItsOwnKind) {
  declare("listprop marks double\n");
  ASSERT_NE(list("marks"), nullptr);
  EXPECT_TRUE(list("marks")->empty());

  apply(phMakeListResizeEdit(component.get(), "marks", true, -1));

  auto marks = list("marks");
  ASSERT_NE(marks, nullptr);
  ASSERT_EQ(marks->size(), 1u);
  // A number, not an empty slot: a row of the wrong kind is one no editor
  // accepts, which is what "the button does nothing" looked like.
  EXPECT_TRUE(marks->front().isNumeric())
      << "the new row has no editable value";
  EXPECT_DOUBLE_EQ(marks->front().toDouble(), 0.0);
}

TEST_F(PhPropertyEditsTest, RemovingFromAListErasesThatRow) {
  declare("listprop marks double\n");
  auto marks = std::make_shared<std::vector<PhVariant>>();
  marks->push_back(PhVariant(1.0));
  marks->push_back(PhVariant(2.0));
  marks->push_back(PhVariant(3.0));
  component->setProperty("marks", PhVariant(marks));

  apply(phMakeListResizeEdit(component.get(), "marks", false, 1));

  auto left = list("marks");
  ASSERT_NE(left, nullptr);
  ASSERT_EQ(left->size(), 2u);
  EXPECT_DOUBLE_EQ(left->at(1).toDouble(), 3.0);
}

// The one that shipped broken: a map has no end to append to, and the container
// it is held in does not implement pushBack at all.
TEST_F(PhPropertyEditsTest, AddingToAMapNamesTheNewEntry) {
  declare("dictprop marks double\n");
  ASSERT_NE(map("marks"), nullptr);

  apply(phMakeListResizeEdit(component.get(), "marks", true, -1));

  auto marks = map("marks");
  ASSERT_NE(marks, nullptr);
  ASSERT_EQ(marks->size(), 1u) << "the entry was never added";
  EXPECT_TRUE(marks->contains("key"));

  // ...and a second one cannot land on the first, which would replace it
  // rather than add anything.
  apply(phMakeListResizeEdit(component.get(), "marks", true, -1));
  marks = map("marks");
  ASSERT_EQ(marks->size(), 2u);
  EXPECT_TRUE(marks->contains("key2"));
}

TEST_F(PhPropertyEditsTest, RemovingFromAMapErasesTheEntryAtThatRow) {
  declare("dictprop marks double\n");
  auto entries = std::make_shared<std::map<std::string, PhVariant>>();
  entries->emplace("a", PhVariant(1.0));
  entries->emplace("b", PhVariant(2.0));
  component->setProperty("marks", PhVariant(entries));

  // Row 1, which is "b": the keys are sorted, so a row does not move under the
  // user between one snapshot and the next.
  apply(phMakeListResizeEdit(component.get(), "marks", false, 1));

  auto left = map("marks");
  ASSERT_NE(left, nullptr);
  ASSERT_EQ(left->size(), 1u);
  EXPECT_TRUE(left->contains("a"));
}

TEST_F(PhPropertyEditsTest, RenamingAMapKeyKeepsItsValue) {
  declare("dictprop marks double\n");
  auto entries = std::make_shared<std::map<std::string, PhVariant>>();
  entries->emplace("a", PhVariant(1.0));
  entries->emplace("b", PhVariant(2.0));
  component->setProperty("marks", PhVariant(entries));

  apply(phMakeMapKeyEdit(component.get(), "marks", 0, "renamed"));

  auto renamed = map("marks");
  ASSERT_NE(renamed, nullptr);
  ASSERT_EQ(renamed->size(), 2u);
  ASSERT_TRUE(renamed->contains("renamed"));
  EXPECT_DOUBLE_EQ(renamed->at("renamed").toDouble(), 1.0);
}

TEST_F(PhPropertyEditsTest, ANameThatWouldLoseAnEntryIsRefused) {
  declare("dictprop marks double\n");
  auto entries = std::make_shared<std::map<std::string, PhVariant>>();
  entries->emplace("a", PhVariant(1.0));
  entries->emplace("b", PhVariant(2.0));
  component->setProperty("marks", PhVariant(entries));

  // Onto a name already taken: the entry that has it would be replaced.
  EXPECT_FALSE(phMakeMapKeyEdit(component.get(), "marks", 0, "b").has_value());
  // ...and onto nothing at all, which no row could address afterwards.
  EXPECT_FALSE(phMakeMapKeyEdit(component.get(), "marks", 0, "").has_value());
  EXPECT_EQ(map("marks")->size(), 2u);
}

// Writing a row is the other half: a list writes by position, a map by the key
// at that position.
TEST_F(PhPropertyEditsTest, AnObjectReferenceRowTakesTheIdItWasGiven) {
  declare("dictprop targets Node3d\n");
  apply(phMakeListResizeEdit(component.get(), "targets", true, -1));

  apply(phMakeListStringElementEdit(component.get(), "targets", 0, "some-id"));

  auto targets = map("targets");
  ASSERT_NE(targets, nullptr);
  ASSERT_EQ(targets->size(), 1u);
  EXPECT_EQ(targets->at("key").toString(), "some-id");
}

// A script's member typed as one of the scene's objects: a picker over those of
// that type, which stores the id it was given.
TEST_F(PhPropertyEditsTest, AScriptsReferenceIsOfferedTheObjectsOfItsType) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);
  auto studio = std::make_shared<PhScene3d>();
  PhNode3d *target = studio->createNode("Target");
  ASSERT_TRUE(scenes->registerScene("scenes/refs.scene", studio));
  ASSERT_TRUE(scenes->loadScene(scenes->getSceneId("scenes/refs.scene")));
  ASSERT_NE(target, nullptr);
  auto *mesh = target->createComponent("MeshComponent3d");
  ASSERT_NE(mesh, nullptr);
  declare("objprop target Node3d\n");

  QVariantMap row =
      rowNamed(phReflectedPropertiesFor(component.get(), component->typeInfo()),
               "target");
  EXPECT_EQ(row.value("typeName").toString(), "ref");
  EXPECT_EQ(row.value("refTypeName").toString(), "Node3d");
  EXPECT_EQ(row.value("value").toString(), "");

  QStringList offered;
  for (const QVariant &candidate : phRefCandidates("Node3d", nullptr, nullptr))
    offered << candidate.toMap().value("id").toString();
  EXPECT_TRUE(offered.contains(QString::fromStdString(target->id())));
  EXPECT_FALSE(offered.contains(QString::fromStdString(mesh->id())));

  apply(phMakeRefEdit(component.get(), "target", target->id(), nullptr));
  row =
      rowNamed(phReflectedPropertiesFor(component.get(), component->typeInfo()),
               "target");
  EXPECT_EQ(row.value("value").toString(),
            QString::fromStdString(target->id()));
  EXPECT_EQ(row.value("valueName").toString(), "refs / Target (Node)");
  scenes->unregisterScene("scenes/refs.scene");
}

TEST_F(PhPropertyEditsTest, AnObjectReferenceRowStartsEmptyRatherThanNull) {
  declare("listprop targets Node3d\n");
  apply(phMakeListResizeEdit(component.get(), "targets", true, -1));

  auto targets = list("targets");
  ASSERT_NE(targets, nullptr);
  ASSERT_EQ(targets->size(), 1u);
  // An id, empty for now. A null slot of some other shape could not be written
  // to by the picker that the row is drawn with.
  EXPECT_TRUE(targets->front().isString());
  EXPECT_TRUE(targets->front().toString().empty());
}

TEST_F(PhPropertyEditsTest, ResourceEditKeepsItsRowsUntilTheGestureEnds) {
  PhPropertyModel model;
  auto box = std::make_shared<PhBoxMesh3dResource>();
  model.setResource(box);

  int resourceChanges = 0;
  int revisionChanges = 0;
  QObject::connect(&model, &PhPropertyModel::resourceChanged,
                   [&resourceChanges] { ++resourceChanges; });
  QObject::connect(&model, &PhPropertyModel::revisionChanged,
                   [&revisionChanges] { ++revisionChanges; });

  model.beginEdit();
  model.setResourceProperty("size", QVariantMap{{"x", 2.0}});

  EXPECT_FLOAT_EQ(box->size().x(), 2.0f);
  EXPECT_EQ(resourceChanges, 0);
  EXPECT_EQ(revisionChanges, 0);

  model.endEdit();
  EXPECT_EQ(resourceChanges, 1);
  EXPECT_EQ(revisionChanges, 1);
}

TEST_F(PhPropertyEditsTest, ReflectionControlsWhichPropertyRowsAreVisible) {
  PhType<ConditionalRowsFixture> registration("ConditionalRowsFixture");
  registration.property("enabled", &ConditionalRowsFixture::enabled)
      .property("mode", &ConditionalRowsFixture::mode)
      // Naming a bool property: shown while it is true.
      .property("enabledValue", &ConditionalRowsFixture::enabledValue)
      .meta(PhMeta::EditorVisibleWhen, "enabled")
      // Naming a property that is not a bool needs the value to match.
      .property("modeValue", &ConditionalRowsFixture::modeValue)
      .meta(PhMeta::EditorVisibleWhen, "mode")
      .meta(PhMeta::EditorVisibleEquals, 2)
      // Naming an answer the type derives, for a condition no single property
      // holds.
      .property("derivedValue", &ConditionalRowsFixture::derivedValue)
      .meta(PhMeta::EditorVisibleWhen, "ready")
      .readOnlyProperty("ready", &ConditionalRowsFixture::ready)
      .meta(PhMeta::EditorVisible, false);

  ConditionalRowsFixture fixture;
  PhTypeInfo *type = PhTypeRegistry::getType<ConditionalRowsFixture>();
  ASSERT_NE(type, nullptr);

  QVariantList rows = phReflectedPropertiesFor(&fixture, type);
  EXPECT_FALSE(hasProperty(rows, "enabledValue"));
  EXPECT_FALSE(hasProperty(rows, "modeValue"));
  EXPECT_FALSE(hasProperty(rows, "derivedValue"));
  // Naming a property does not change whether it is a row: "enabled" is one
  // and also answers for another, "ready" only answers.
  EXPECT_TRUE(hasProperty(rows, "enabled"));
  EXPECT_FALSE(hasProperty(rows, "ready"));

  fixture.enabled = true;
  rows = phReflectedPropertiesFor(&fixture, type);
  EXPECT_TRUE(hasProperty(rows, "enabledValue"));
  EXPECT_FALSE(hasProperty(rows, "modeValue"));
  EXPECT_FALSE(hasProperty(rows, "derivedValue"));

  // Equality, not truthiness: a non-zero mode that is not the expected one
  // leaves the row hidden, while the derived answer already says yes.
  fixture.mode = 1;
  rows = phReflectedPropertiesFor(&fixture, type);
  EXPECT_FALSE(hasProperty(rows, "modeValue"));
  EXPECT_TRUE(hasProperty(rows, "derivedValue"));

  fixture.mode = 2;
  rows = phReflectedPropertiesFor(&fixture, type);
  EXPECT_TRUE(hasProperty(rows, "enabledValue"));
  EXPECT_TRUE(hasProperty(rows, "modeValue"));
  EXPECT_TRUE(hasProperty(rows, "derivedValue"));
}

TEST_F(PhPropertyEditsTest, AnUndecidableConditionHidesTheRow) {
  struct MissingConditionFixture {
    std::string value = "value";
  };

  PhType<MissingConditionFixture> registration("MissingConditionFixture");
  registration.property("value", &MissingConditionFixture::value)
      .meta(PhMeta::EditorVisibleWhen, "typoed");

  MissingConditionFixture fixture;
  PhTypeInfo *type = PhTypeRegistry::getType<MissingConditionFixture>();
  ASSERT_NE(type, nullptr);

  // A key is a string, so a condition can name nothing at all. Hiding the row
  // is what makes that visible instead of silently showing it unconditionally.
  EXPECT_FALSE(hasProperty(phReflectedPropertiesFor(&fixture, type), "value"));
}

TEST_F(PhPropertyEditsTest,
       MediaPlayerOnlyShowsTransportRowsForPositionedSources) {
  PhMediaPlayerLayerComponent player2d;
  PhMediaPlayerComponent3d player3d;

  expectMediaTransportRows(player2d, false);
  expectMediaTransportRows(player3d, false);

  auto movie = std::make_shared<PhMovieResource>();
  auto movieSource = std::static_pointer_cast<PhResource>(movie);
  player2d.setSource(movieSource);
  player3d.setSource(movieSource);
  expectMediaTransportRows(player2d, true);
  expectMediaTransportRows(player3d, true);

  // A device is a source too, read through one of its sensors.
  auto webcam = std::make_shared<PhWebCameraResource>();
  auto liveSource = std::static_pointer_cast<PhResource>(webcam);
  player2d.setSource(liveSource);
  player3d.setSource(liveSource);
  expectMediaTransportRows(player2d, false, true);
  expectMediaTransportRows(player3d, false, true);

  const QVariantList rows = phReflectedPropertiesFor(
      &player2d, PhTypeRegistry::getType<PhMediaPlayerLayerComponent>());
  EXPECT_TRUE(hasProperty(rows, "flipHorizontal"));
  EXPECT_TRUE(hasProperty(rows, "flipVertical"));
}

TEST_F(PhPropertyEditsTest, WarpOnlyShowsTheSplineRowsInWarpMode) {
  PhWarpLayerComponent warp;
  PhTypeInfo *type = PhTypeRegistry::getType<PhWarpLayerComponent>();
  ASSERT_NE(type, nullptr);

  const auto rowsNow = [&] {
    return std::array{
        phReflectedPropertiesFor(&warp, type),
        phReflectedPropertiesFor(describeSceneObject(warp)),
    };
  };
  const auto expectSplineRows = [](const auto &rows, bool visible) {
    for (const QVariantList &rowSet : rows) {
      // The mode itself, and the one setting both modes use.
      EXPECT_TRUE(hasProperty(rowSet, "warpMode"));
      EXPECT_TRUE(hasProperty(rowSet, "tessellation"));
      EXPECT_EQ(hasProperty(rowSet, "interpolation"), visible);
      EXPECT_EQ(hasProperty(rowSet, "grid"), visible);
      // The stored value object: serialized, but never a row -- the panel
      // resolves editors by type name and has none for it, so it would draw a
      // label with nothing beside it.
      EXPECT_FALSE(hasProperty(rowSet, "warp"));
    }
  };

  // A keystone is a homography through four corners: it reads neither.
  ASSERT_EQ(warp.warpMode(), PhWarpMode::Keystone);
  expectSplineRows(rowsNow(), false);

  warp.setWarpMode(PhWarpMode::Warp);
  expectSplineRows(rowsNow(), true);

  warp.setWarpMode(PhWarpMode::Keystone);
  expectSplineRows(rowsNow(), false);
}

// End to end over a threaded runtime: an edit made the way the panel makes one
// reaches the rows the panel draws, without a second interaction.
//
// What this does NOT pin: which of the two refreshes gets it there. The
// per-commit refresh in setLayerComponentProperty already waits for the
// publish, so the test passes even when the gesture-end refresh in finishEdit
// does not. Anything that relies on the gesture-end refresh alone needs its own
// test.
TEST_F(PhPropertyEditsTest,
       AThreadedEditReachesTheRowsWithoutASecondInteraction) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);

  constexpr auto sceneName = "property-visibility-publish-test";
  auto scene = std::make_shared<SlowDirectorySceneComposite>();
  auto *node = scene->createLayerWithComponent("WarpLayerComponent", "Warp");
  ASSERT_NE(node, nullptr);
  ASSERT_TRUE(scenes->registerScene(sceneName, scene));

  auto runtime = scenes->findRuntimeForSceneId(scene->id());
  ASSERT_NE(runtime, nullptr);
  runtime->setThreaded(true);

  PhPropertyModel model;
  model.setNodeId(scene->id(), node->id());

  const auto warpRows = [&model] {
    const QVariantList components = model.components();
    return components.isEmpty()
               ? QVariantList()
               : components.front().toMap()["properties"].toList();
  };

  ASSERT_TRUE(pumpUntil([&] { return hasProperty(warpRows(), "warpMode"); }));
  EXPECT_FALSE(hasProperty(warpRows(), "interpolation"));

  // One gesture, as the panel makes it: begin, commit, end.
  scene->delayNextDirectoryPublish();
  model.beginEdit();
  model.setComponentProperty(0, "warpMode",
                             QVariant(static_cast<int>(PhWarpMode::Warp)));
  model.endEdit();

  // No second interaction: the refresh the gesture itself queued has to be the
  // one that shows the spline rows.
  const bool appeared =
      pumpUntil([&] { return hasProperty(warpRows(), "interpolation"); });

  runtime->setThreaded(false);
  scenes->unregisterScene(sceneName);
  EXPECT_TRUE(appeared);
}

// Why a discrete control must close its edit gesture.
//
// Refreshes are suppressed while a gesture is open, so the field being dragged
// is not torn down mid-drag (see ResourceEditKeepsItsRowsUntilTheGestureEnds).
// That is deliberate here -- and it is why a control that finishes its edit in
// one action has to say so. PhComboField kept focus after a pick and waited for
// focus to leave, which left the gesture open: the value reached the scene (the
// viewport showed it) while the panel kept drawing the pre-edit rows until the
// user clicked something else.
TEST_F(PhPropertyEditsTest, AnOpenGestureHoldsTheRowsUntilItCloses) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);

  constexpr auto sceneName = "property-open-gesture-test";
  auto scene = std::make_shared<SlowDirectorySceneComposite>();
  auto *node = scene->createLayerWithComponent("WarpLayerComponent", "Warp");
  ASSERT_NE(node, nullptr);
  ASSERT_TRUE(scenes->registerScene(sceneName, scene));

  auto runtime = scenes->findRuntimeForSceneId(scene->id());
  ASSERT_NE(runtime, nullptr);
  runtime->setThreaded(true);

  PhPropertyModel model;
  model.setNodeId(scene->id(), node->id());

  const auto warpRows = [&model] {
    const QVariantList components = model.components();
    return components.isEmpty()
               ? QVariantList()
               : components.front().toMap()["properties"].toList();
  };
  ASSERT_TRUE(pumpUntil([&] { return hasProperty(warpRows(), "warpMode"); }));

  // The sequence a dropdown used to produce: begin, commit, and no end,
  // because the field still had focus.
  model.beginEdit();
  model.setComponentProperty(0, "warpMode",
                             QVariant(static_cast<int>(PhWarpMode::Warp)));

  // The edit reaches the scene either way -- this is what the viewport draws.
  PhWarpMode liveMode = PhWarpMode::Keystone;
  ASSERT_TRUE(pumpUntil([&] {
    runtime->runTaskSync([&](PhScene &) {
      if (auto *warp = node->getComponent<PhWarpLayerComponent>())
        liveMode = warp->warpMode();
    });
    return liveMode == PhWarpMode::Warp;
  }));

  // The rows do not, while the gesture is open.
  EXPECT_FALSE(hasProperty(warpRows(), "interpolation"));

  model.endEdit();
  const bool appeared =
      pumpUntil([&] { return hasProperty(warpRows(), "interpolation"); });

  runtime->setThreaded(false);
  scenes->unregisterScene(sceneName);
  EXPECT_TRUE(appeared);
}

// The panel is made again for other rows, and not for another value: the field
// that is clicked next would be gone before the button is let go.
TEST_F(PhPropertyEditsTest, AnEditedValueLeavesThePanelAsItIs) {
  auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
  auto *commands = PhEngine::instance().findSubsystem<PhCommandServer>();
  constexpr auto sceneName = "property-edited-value-test";
  auto scene = std::make_shared<PhSceneComposite>();
  auto *node = scene->createLayerWithComponent("WarpLayerComponent", "A");
  ASSERT_NE(node, nullptr);
  ASSERT_TRUE(scenes.registerScene(sceneName, scene));
  auto runtime = scenes.findRuntimeForSceneId(scene->id());
  ASSERT_NE(runtime, nullptr);
  runtime->setThreaded(true);
  {
    PhPropertyModel model;
    model.setCommandServer(commands);
    model.setNodeId(scene->id(), node->id());
    ASSERT_TRUE(pumpUntil([&] { return !model.components().isEmpty(); }));
    int rebuilt = 0;
    QObject::connect(&model, &PhPropertyModel::nodeChanged, [&] { ++rebuilt; });
    const auto shown = [&] {
      return model.changedRow("node:opacity").toMap().value("value");
    };

    model.beginEdit();
    model.setTransformProperty("opacity", 0.25);
    const qulonglong before = model.revision();
    model.endEdit();
    EXPECT_TRUE(pumpUntil([&] { return shown().toDouble() == 0.25; }));
    EXPECT_EQ(transformRow(model, "opacity").value("value").toDouble(), 0.25);
    EXPECT_GT(model.revision(), before)
        << "for what was typed and not taken to go";
    commands->undo();
    EXPECT_TRUE(pumpUntil([&] { return !shown().isValid(); }));
    EXPECT_EQ(transformRow(model, "opacity").value("value").toDouble(), 1.0);
    EXPECT_EQ(rebuilt, 0);

    model.setComponentProperty(0, "warpMode",
                               QVariant(static_cast<int>(PhWarpMode::Warp)));
    EXPECT_TRUE(pumpUntil([&] { return rebuilt > 0; })) << "other rows";
  }
  runtime->setThreaded(false);
  commands->clear();
  scenes.unregisterScene(sceneName);
}

// What a component only tells is followed while its scene plays, whether the//
// node was chosen before the scene started or after, without its rows being
// made again: one of them may be being typed in.
TEST_F(PhPropertyEditsTest, WhatAComponentTellsIsFollowedWhileTheScenePlays) {
  auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
  constexpr auto sceneName = "property-live-rows-test";
  auto scene = std::make_shared<PhScene3d>();
  auto *node = scene->createNode("Counter");
  node->addComponent(std::make_shared<PhTickingComponent3d>());
  ASSERT_TRUE(scenes.registerScene(sceneName, scene));
  auto runtime = scenes.findRuntimeForSceneId(scene->id());
  ASSERT_NE(runtime, nullptr);
  runtime->setThreaded(true);
  const auto onScene = [&](auto &&act) {
    runtime->runTaskSync([&](PhScene &) { act(); });
  };

  const auto ticks = [](const PhPropertyModel &model) {
    return model.liveRows()
        .value("0:ticks")
        .toMap()
        .value("value")
        .toLongLong();
  };
  const auto goesUp = [&](PhPropertyModel &model) {
    return pumpUntil([&] { return ticks(model) > 0; }) &&
           pumpUntil([&, seen = ticks(model)] { return ticks(model) > seen; });
  };
  {
    PhPropertyModel before;
    before.setNodeId(scene->id(), node->id());
    EXPECT_FALSE(before.scenePlaying());
    onScene([&] { scene->start(); });
    EXPECT_TRUE(pumpUntil([&] { return before.scenePlaying(); }));
    int rebuilt = 0;
    QObject::connect(&before, &PhPropertyModel::nodeChanged,
                     [&] { ++rebuilt; });
    EXPECT_TRUE(goesUp(before));
    // So is what can be set too but is not kept, as where a player is.
    EXPECT_GT(before.liveRows()["0:position"].toMap()["value"].toDouble(), 0.0);
    EXPECT_FALSE(before.liveRows().contains("0:kept"));
    // One that is kept is told by itself.
    EXPECT_TRUE(pumpUntil([&] {
      return before.changedRow("0:kept").toMap()["value"].toDouble() > 0.0;
    }));
    EXPECT_FALSE(before.changedRow("0:ticks").isValid());
    EXPECT_EQ(rebuilt, 0);

    PhPropertyModel after;
    after.setNodeId(scene->id(), node->id());
    EXPECT_TRUE(after.scenePlaying());
    EXPECT_TRUE(goesUp(after));

    onScene([&] { scene->stop(); });
    EXPECT_TRUE(pumpUntil([&] { return !after.scenePlaying(); }));
  }
  runtime->setThreaded(false);
  scenes.unregisterScene(sceneName);
}

// What a script or an agent sets is no command: no history change says so.
TEST_F(PhPropertyEditsTest, WhatIsSetFromElsewhereIsFollowed) {
  auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
  constexpr auto sceneName = "property-elsewhere-test";
  auto scene = std::make_shared<PhSceneComposite>();
  auto *a = scene->createLayerWithComponent("WarpLayerComponent", "A");
  auto *b = scene->createLayerWithComponent("WarpLayerComponent", "B");
  ASSERT_TRUE(a && b);
  ASSERT_TRUE(scenes.registerScene(sceneName, scene));
  auto runtime = scenes.findRuntimeForSceneId(scene->id());
  ASSERT_NE(runtime, nullptr);
  runtime->setThreaded(true);
  const auto onScene = [&](auto &&act) {
    runtime->runTaskSync([&](PhScene &) { act(); });
  };
  {
    PhPropertyModel model;
    model.setNodeId(scene->id(), a->id());
    ASSERT_TRUE(pumpUntil([&] { return !model.components().isEmpty(); }));
    int rebuilt = 0;
    QStringList told;
    QObject::connect(&model, &PhPropertyModel::nodeChanged, [&] { ++rebuilt; });
    QObject::connect(&model, &PhPropertyModel::rowChanged,
                     [&](const QString &key) { told.append(key); });
    const auto opacity = [&] {
      return model.changedRow("node:opacity").toMap().value("value");
    };

    // Of that row alone, for what is typed in another one to stay.
    onScene([&] { a->setOpacity(0.25f); });
    EXPECT_TRUE(pumpUntil([&] { return opacity().toDouble() == 0.25; }));
    EXPECT_EQ(told, QStringList{"node:opacity"});
    onScene([&] { a->setOpacity(1.0f); });
    EXPECT_TRUE(pumpUntil([&] { return !opacity().isValid(); }))
        << "as the panel was made";
    EXPECT_EQ(told.size(), 2);
    EXPECT_EQ(rebuilt, 0);

    // Other rows are there: the panel is made again.
    onScene([&] {
      a->getComponent<PhWarpLayerComponent>()->setWarpMode(PhWarpMode::Warp);
    });
    EXPECT_TRUE(pumpUntil([&] {
      return hasProperty(
          model.components()[0].toMap().value("properties").toList(),
          "interpolation");
    }));
    onScene([&] { a->setName("Renamed"); });
    EXPECT_TRUE(pumpUntil([&] { return model.headerName() == "Renamed"; }));
    const int made = rebuilt;
    pumpUntil([] { return false; }, 400);
    EXPECT_EQ(rebuilt, made) << "and then left alone";

    // Not under the hand.
    model.beginEdit();
    onScene([&] { a->setOpacity(0.5f); });
    pumpUntil([] { return false; }, 400);
    EXPECT_FALSE(opacity().isValid());
    model.endEdit();
    EXPECT_TRUE(pumpUntil([&] {
      return transformRow(model, "opacity").value("value").toDouble() == 0.5;
    }));

    // Of several nodes, whether they still have the same.
    PhSelectionModel selection;
    selection.pick(PhSelectionModel::Kind::Node, scene->id(),
                   std::vector<std::string>{b->id(), a->id()},
                   PhSelectOp::Replace);
    onScene([&] { b->setOpacity(0.5f); });
    model.setSelection(selection.current());
    ASSERT_FALSE(transformRow(model, "opacity").value("mixed").toBool());
    onScene([&] { b->setOpacity(0.75f); });
    EXPECT_TRUE(pumpUntil([&] {
      return model.changedRow("node:opacity").toMap().value("mixed").toBool();
    }));
  }
  runtime->setThreaded(false);
  scenes.unregisterScene(sceneName);
}

TEST_F(PhPropertyEditsTest, AGraphNodeSetFromElsewhereIsFollowed) {
  auto &scenes = PhEngine::instance().getSubsystem<PhSceneServer>();
  constexpr auto sceneName = "property-elsewhere-graph-test";
  auto scene = std::make_shared<PhGraphScene>();
  auto *lookup = dynamic_cast<PhLookupNode *>(
      scene->graph().addNode(std::make_shared<PhLookupNode>()));
  ASSERT_NE(lookup, nullptr);
  ASSERT_TRUE(scenes.registerScene(sceneName, scene));
  auto runtime = scenes.findRuntimeForSceneId(scene->id());
  ASSERT_NE(runtime, nullptr);
  runtime->setThreaded(true);
  {
    PhPropertyModel model;
    model.setObjectId(scene->id(), lookup->id());
    const auto fallback = [&] {
      return rowNamed(model.objectProperties(), "fallback")
          .value("value")
          .toString();
    };
    ASSERT_TRUE(pumpUntil([&] { return !model.objectProperties().isEmpty(); }));
    pumpUntil([] { return false; }, 300);
    int told = 0;
    QObject::connect(&model, &PhPropertyModel::objectChanged, [&] { ++told; });
    pumpUntil([] { return false; }, 300);
    EXPECT_EQ(told, 0) << "nothing changed";
    runtime->runTaskSync([&](PhScene &) { lookup->setFallback("other"); });
    EXPECT_TRUE(pumpUntil([&] { return fallback() == "other"; }));
  }
  runtime->setThreaded(false);
  scenes.unregisterScene(sceneName);
}

// The addressing itself, which is what the edits above are made of.
TEST_F(PhPropertyEditsTest, RowsAreAddressedTheWayTheirContainerAddressesThem) {
  declare("dictprop marks double\n");
  auto entries = std::make_shared<std::map<std::string, PhVariant>>();
  entries->emplace("a", PhVariant(1.0));
  entries->emplace("b", PhVariant(2.0));
  component->setProperty("marks", PhVariant(entries));

  PhVariant current;
  void *ptr = nullptr;
  PhContainerInfo *container =
      phResolveListProperty(component.get(), "marks", current, ptr);
  ASSERT_NE(container, nullptr);

  const std::vector<PhVariant> keys = phContainerKeys(container, ptr);
  ASSERT_EQ(keys.size(), 2u);
  EXPECT_EQ(keys.front().toString(), "a");
  EXPECT_DOUBLE_EQ(phContainerElementAt(container, ptr, 1, keys).toDouble(),
                   2.0);

  EXPECT_TRUE(phSetContainerElementAt(container, ptr, 1, PhVariant(9.0)));
  EXPECT_DOUBLE_EQ(phContainerElementAt(container, ptr, 1, keys).toDouble(),
                   9.0);
  // Past the end is refused rather than ignored: an edit that silently does
  // nothing is the failure this whole file exists for.
  EXPECT_FALSE(phSetContainerElementAt(container, ptr, 5, PhVariant(1.0)));
}

// A script's container carries no element type in C++ -- one container type
// serves every element type -- so the row editor comes from the name beside it.
TEST_F(PhPropertyEditsTest, TheRowEditorComesFromTheDeclaredElementType) {
  declare("listprop marks double\nlistprop labels string\n");
  PhTypeInfo *type = PhTypeRegistry::findType("Holder");
  ASSERT_NE(type, nullptr);

  EXPECT_EQ(phElementKindByName(
                type->findProperty("marks")->meta(PhMeta::ElementType)),
            "float");
  EXPECT_EQ(phElementKindByName(
                type->findProperty("labels")->meta(PhMeta::ElementType)),
            "string");
  // And a type nothing can draw says so, rather than guessing.
  EXPECT_TRUE(phElementKindByName("Engine").isEmpty());
}

// ⚠️ A graph node is drawn from the same rows on the canvas and in the panel.
// The panel used to read only the node's own class, so what a base declares --
// the reader every RFID node shares -- was on the canvas and nowhere else; the
// canvas had its own reading of the types, so that reader was plain text there.
TEST_F(PhPropertyEditsTest, AGraphNodeShowsTheRowsItsNodeBasesDeclare) {
  PhRfidBlockReadNode node;
  const QVariantList rows = phGraphNodeProperties(&node);

  // The reader is a device asset, picked like any other asset reference.
  const QVariantMap reader = rowNamed(rows, "device");
  EXPECT_EQ(reader.value("typeName").toString(), "ref");
  EXPECT_EQ(reader.value("refTypeName").toString(), "SensorSourceResource");
  EXPECT_EQ(rowNamed(rows, "keyKind").value("typeName").toString(), "enum");
  EXPECT_TRUE(hasProperty(rows, "triggerPolicy"));

  // GraphNode and below are what the canvas draws its own way.
  EXPECT_FALSE(hasProperty(rows, "position"));
  EXPECT_FALSE(hasProperty(rows, "executionPolicy"));
  EXPECT_FALSE(hasProperty(rows, "name"));
}

// The tooltip names what a row edits, and live and threaded inspection have to
// name it alike.
TEST_F(PhPropertyEditsTest, EveryRowNamesTheTypeItEdits) {
  PhLookupNode lookup;
  PhSetPropertyNode setter;
  PhRfidBlockReadNode reader;
  const QVariantList lookupRows = phGraphNodeProperties(&lookup);
  const QVariantList setterRows = phGraphNodeProperties(&setter);
  const QVariantList readerRows = phGraphNodeProperties(&reader);

  EXPECT_EQ(rowNamed(lookupRows, "table").value("typeLabel").toString(),
            "Map<string, string>");
  EXPECT_EQ(rowNamed(lookupRows, "fallback").value("typeLabel").toString(),
            "string");
  EXPECT_EQ(rowNamed(setterRows, "targetId").value("typeLabel").toString(),
            "Object");
  EXPECT_EQ(rowNamed(setterRows, "property").value("typeLabel").toString(),
            "string");
  EXPECT_EQ(rowNamed(readerRows, "keyKind").value("typeLabel").toString(),
            "RfidKeyKind");

  for (const QVariant &row : phGraphNodeProperties(&lookup))
    EXPECT_FALSE(row.toMap().value("typeLabel").toString().isEmpty())
        << row.toMap().value("name").toString().toStdString();
  const QVariantList threaded =
      phReflectedPropertiesFor(describeSceneObject(lookup));
  for (const QVariant &row : threaded)
    EXPECT_EQ(row.toMap().value("typeLabel"),
              rowNamed(lookupRows, row.toMap().value("name").toString())
                  .value("typeLabel"))
        << row.toMap().value("name").toString().toStdString();
}

// ⚠️ A group's inputs are its settings, and a part unpacked into one keeps the
// values typed there: without a row they would act with nothing showing them.
TEST_F(PhPropertyEditsTest, AGroupsInputsAreSetWhereItIsPlaced) {
  PhGroupNode group;
  for (auto *node : group.container().nodes())
    if (auto *input = dynamic_cast<PhGraphInputNode *>(node))
      input->setParameters({"speed (number)", "note (json)", "camera (texture)",
                            "levels (channels)"});
  const QVariantList before = phGraphNodeProperties(&group);
  EXPECT_EQ(rowNamed(before, "pin:speed").value("typeName"), "double");
  // Nothing to type for a picture.
  EXPECT_FALSE(hasProperty(before, "pin:camera"));

  const auto set = [&](const char *row, const QVariant &value) {
    const auto edit = phMakeValueEdit(&group, row, value);
    ASSERT_TRUE(edit.has_value());
    edit->target.get()->setProperty(edit->name, edit->value);
  };
  set("pin:speed", 0.8);
  set("pin:note", QStringLiteral("{\"a\":1}"));
  EXPECT_DOUBLE_EQ(group.findInput("speed")->value().toDouble(), 0.8);
  EXPECT_EQ(phValueText(group.findInput("note")->value()), "{\"a\":1}");
  EXPECT_DOUBLE_EQ(rowNamed(phGraphNodeProperties(&group), "pin:speed")
                       .value("value")
                       .toDouble(),
                   0.8);
  EXPECT_FALSE(phMakeValueEdit(&group, "pin:gone", 1.0));

  // One number is typed for all the channels.
  EXPECT_EQ(rowNamed(before, "pin:levels").value("typeName"), "double");
  set("pin:levels", 0.5);
  EXPECT_DOUBLE_EQ(group.findInput("levels")->value().toDouble(), 0.5);
}

// Channels are shown by their names, as many as there is room for.
TEST_F(PhPropertyEditsTest, ChannelsReadAsTheirNamesAndNumbers) {
  const auto shown = [](PhChannels::Names names, std::vector<double> values) {
    return phPortValueText(PhVariant(std::make_shared<PhChannels>(
        std::make_shared<const PhChannels::Names>(std::move(names)),
        std::move(values))));
  };
  EXPECT_EQ(shown({"low", "high"}, {0.5, 2.0}), "low 0.5, high 2");
  const QString many = shown({}, std::vector<double>(512, 1.0));
  EXPECT_TRUE(many.startsWith("ch1 1, ch2 1, "));
  EXPECT_TRUE(many.endsWith("(512 channels)"));
  EXPECT_LT(many.size(), 160);
}

// A method is chosen from those its target has, and its parameters are typed
// where it is called.
TEST_F(PhPropertyEditsTest, ACalledMethodsArgumentsAreRows) {
  PhCallMethodNode node;
  node.setAsset(std::static_pointer_cast<PhResource>(
      std::make_shared<PhMovieResource>()));
  EXPECT_FALSE(hasProperty(phGraphNodeProperties(&node), "pin:position"));
  node.addInput("position", "number");
  const auto edit = phMakeValueEdit(&node, "pin:position", 2.5);
  ASSERT_TRUE(edit.has_value());
  edit->target.get()->setProperty(edit->name, edit->value);
  EXPECT_DOUBLE_EQ(rowNamed(phGraphNodeProperties(&node), "pin:position")
                       .value("value")
                       .toDouble(),
                   2.5);
  // The pulse is no setting.
  EXPECT_FALSE(hasProperty(phGraphNodeProperties(&node), "pin:trigger"));
}

// ⚠️ An object reference stores the id it was given. The panel resolved every
// picked id as a resource, so choosing a Set Property node's target there found
// nothing and silently changed nothing.
TEST_F(PhPropertyEditsTest, AnObjectReferenceStoresThePickedId) {
  PhSetPropertyNode setter;
  const auto edit = phMakeRefEdit(&setter, "targetId", "A1B2C3", nullptr);
  ASSERT_TRUE(edit.has_value());
  static_cast<PhObject &>(setter).setProperty(edit->name, edit->value);
  EXPECT_EQ(setter.targetId(), "A1B2C3");
}

TEST_F(PhPropertyEditsTest,
       AResourceReferenceRefusesAnIdThatResolvedToNothing) {
  PhMediaPlayerLayerComponent player;
  ASSERT_EQ(
      rowNamed(
          phReflectedPropertiesFor(
              &player, PhTypeRegistry::getType<PhMediaPlayerLayerComponent>()),
          "source")
          .value("typeName")
          .toString(),
      "ref");
  EXPECT_FALSE(phMakeRefEdit(&player, "source", "missing", nullptr));
  // Empty is the clear button.
  EXPECT_TRUE(phMakeRefEdit(&player, "source", "", nullptr));
}

// A row declared on a base commits like any other: the node body edits the
// key of an RFID node as readily as its own rows.
TEST_F(PhPropertyEditsTest, AValueEditReachesAPropertyOfABase) {
  PhRfidBlockReadNode node;
  const auto edit =
      phMakeValueEdit(&node, "keyName", QVariant(QStringLiteral("door")));
  ASSERT_TRUE(edit.has_value());
  node.setProperty(edit->name, edit->value);
  EXPECT_EQ(node.keyName(), "door");
}

// A curve and a gradient go to their editors and come back whole.
TEST_F(PhPropertyEditsTest, ACurveAndAGradientAreEditedAsTheirRows) {
  PhParticleResource particles;
  QVariantMap row = rowNamed(phResourceProperties(&particles), "colorOverLife");
  EXPECT_EQ(row.value("typeName").toString(), "Gradient");
  QVariantList stops = row.value("value").toMap().value("stops").toList();
  ASSERT_FALSE(stops.isEmpty());
  QVariantMap first = stops[0].toMap();
  EXPECT_EQ(first.value("color").toMap().value("g").toDouble(), 1.0);
  first["color"] = QVariantMap{{"r", 1}, {"g", 0.5}, {"b", 0}, {"a", 1}};
  stops[0] = first;
  auto edit = phMakeValueEdit(&particles, "colorOverLife",
                              QVariantMap{{"stops", stops}});
  ASSERT_TRUE(edit.has_value());
  particles.setProperty(edit->name, edit->value);
  const PhGradient colors = particles.settings()->colorOverLife;
  ASSERT_EQ(colors.stops().size(), size_t(stops.size()));
  EXPECT_EQ(colors.stops()[0].color, PhColor(1.0f, 0.5f, 0.0f, 1.0f));

  row = rowNamed(phResourceProperties(&particles), "sizeOverLife");
  EXPECT_EQ(row.value("typeName").toString(), "AnimationChannel");
  const QVariantList keys{QVariantMap{{"time", 0},
                                      {"value", 0.25},
                                      {"inTangent", 0},
                                      {"outTangent", 1.5},
                                      {"interp", "Bezier"}},
                          QVariantMap{{"time", 1},
                                      {"value", 2},
                                      {"inTangent", -1},
                                      {"outTangent", 0},
                                      {"interp", "Constant"}}};
  edit =
      phMakeValueEdit(&particles, "sizeOverLife", QVariantMap{{"keys", keys}});
  ASSERT_TRUE(edit.has_value());
  particles.setProperty(edit->name, edit->value);
  const PhAnimationChannel size = particles.settings()->sizeOverLife;
  ASSERT_EQ(size.keyCount(), 2u);
  EXPECT_EQ(size.keys()[0].interp, PhKeyInterp::Bezier);
  EXPECT_EQ(size.keys()[0].outTangent, 1.5);
  EXPECT_EQ(size.keys()[1].inTangent, -1.0);
  row = rowNamed(phResourceProperties(&particles), "sizeOverLife");
  const QVariantList back = row.value("value").toMap().value("keys").toList();
  ASSERT_EQ(back.size(), 2);
  EXPECT_EQ(back[0].toMap().value("interp").toString(), "Bezier");

  // Something that is not a curve changes nothing.
  EXPECT_FALSE(phMakeValueEdit(&particles, "sizeOverLife",
                               QVariantMap{{"knots", keys}}));
}

// The panel hands over what its script made, not a plain map.
TEST_F(PhPropertyEditsTest, ACurveTheScriptMadeReachesTheAsset) {
  PhPropertyModel model;
  auto particles = std::make_shared<PhParticleResource>();
  model.setResource(particles);
  QJSEngine script;
  model.setResourceProperty("sizeOverLife",
                            QVariant::fromValue(script.evaluate(
                                "({keys: [{time: 0, value: 0.5, inTangent: 0, "
                                "outTangent: 0, interp: 'Linear'}]})")));
  const PhAnimationChannel size = particles->settings()->sizeOverLife;
  ASSERT_EQ(size.keyCount(), 1u);
  EXPECT_EQ(size.keys()[0].value, 0.5);
  EXPECT_EQ(size.keys()[0].interp, PhKeyInterp::Linear);
}

// ⚠️ A native map's rows have an editor. Its container keeps the value type
// apart from the key and has no element type, which is all the panel asked
// for -- so a Lookup node's table showed, but every row of it was read-only.
TEST_F(PhPropertyEditsTest, ALookupTableCanBeEdited) {
  PhLookupNode lookup;
  const QVariantMap table = rowNamed(phGraphNodeProperties(&lookup), "table");
  EXPECT_EQ(table.value("elementKind").toString(), "string");
  EXPECT_FALSE(table.value("readonly").toBool());
  EXPECT_TRUE(table.value("resizable").toBool());

  auto added = phMakeListResizeEdit(&lookup, "table", /*append=*/true, -1);
  ASSERT_TRUE(added.has_value());
  lookup.setProperty(added->name, added->value);
  auto written =
      phMakeListValueEdit(&lookup, "table", 0, QVariant(QStringLiteral("on")));
  ASSERT_TRUE(written.has_value());
  lookup.setProperty(written->name, written->value);
  ASSERT_EQ(lookup.table().size(), 1u);
  EXPECT_EQ(lookup.table().begin()->second, "on");
}

// ⚠️ Only the C++ prefix comes off a type name -- "Ph" followed by a capital,
// the engine's own rule. Stripping any leading "Ph" showed a physics material
// as "ysics Material".
TEST_F(PhPropertyEditsTest, ATypeNameLosesOnlyThePhPrefix) {
  EXPECT_EQ(phDisplayTypeName("PhysicsMaterialResource"), "Physics Material");
  EXPECT_EQ(phDisplayTypeName("PhMeshRendererComponent3d"), "Mesh Renderer");
  EXPECT_EQ(phDisplayTypeName("PhGraphComponent2d"), "Graph");
  EXPECT_EQ(phReflectedTypeName("PhNode3d"), "Node3d");
  EXPECT_EQ(phReflectedTypeName("PhysicsWorld"), "PhysicsWorld");
}

} // namespace

// Several nodes selected: the panel shows the active one's rows, says where the
// others differ, keeps only the components all of them have, and an edit
// reaches every one -- each from its own value.
TEST_F(PhPropertyEditsTest, AnEditReachesEverySelectedNode) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);
  constexpr auto sceneName = "property-multi-edit-test";
  auto scene = std::make_shared<PhSceneComposite>();
  auto *a = scene->createLayerWithComponent("WarpLayerComponent", "A");
  auto *b = scene->createLayerWithComponent("WarpLayerComponent", "B");
  ASSERT_TRUE(a && b);
  a->addComponent(std::make_shared<PhCanvasLayerComponent>());
  a->setPosition({10.0f, 5.0f});
  b->setPosition({20.0f, 5.0f});
  b->getComponent<PhWarpLayerComponent>()->setWarpMode(PhWarpMode::Warp);
  ASSERT_TRUE(scenes->registerScene(sceneName, scene));
  auto runtime = scenes->findRuntimeForSceneId(scene->id());
  ASSERT_NE(runtime, nullptr);

  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, scene->id(),
                 std::vector<std::string>{b->id(), a->id()},
                 PhSelectOp::Replace);
  ASSERT_EQ(selection.current().activeId(), a->id());
  PhPropertyModel model;
  model.setSelection(selection.current());

  EXPECT_TRUE(channelMixed(model, "position", "x"));
  EXPECT_FALSE(channelMixed(model, "position", "y"));
  EXPECT_FLOAT_EQ(transformValue(model, "position").value("x").toFloat(), 10.0f)
      << "the active one's value";
  ASSERT_EQ(model.components().size(), 1) << "the canvas is only on A";
  EXPECT_EQ(model.hiddenComponentCount(), 1);
  const QVariantMap warpMode = rowNamed(
      model.components().front().toMap()["properties"].toList(), "warpMode");
  EXPECT_TRUE(warpMode.value("mixed").toBool());

  // One channel: each keeps its own other one.
  model.setTransformProperty("position", QVariantMap{{"y", 7.0}});
  model.setComponentProperty(0, "warpMode",
                             QVariant(static_cast<int>(PhWarpMode::Warp)));
  runtime->flush();
  EXPECT_EQ(a->position(), PhVector2f(10.0f, 7.0f));
  EXPECT_EQ(b->position(), PhVector2f(20.0f, 7.0f));
  EXPECT_EQ(a->getComponent<PhWarpLayerComponent>()->warpMode(),
            PhWarpMode::Warp);

  // Alone again, nothing is mixed.
  selection.pick(PhSelectionModel::Kind::Node, scene->id(),
                 std::vector<std::string>{a->id()}, PhSelectOp::Replace);
  model.setSelection(selection.current());
  EXPECT_FALSE(
      rowNamed(model.transformRows(), "position").value("mixed").toBool());
  EXPECT_EQ(model.components().size(), 2);

  scenes->unregisterScene(sceneName);
}

TEST_F(PhPropertyEditsTest, ThreeDimensionalNodesShareTheirEditsToo) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);
  constexpr auto sceneName = "property-multi-edit-3d-test";
  auto scene = std::make_shared<PhScene3d>();
  auto *a = scene->createNode("A");
  auto *b = scene->createNode("B");
  a->transform().setPosition({1.0f, 2.0f, 3.0f});
  b->transform().setPosition({1.0f, 5.0f, 3.0f});
  b->transform().setRotation(PhQuaternionf::fromEuler(0.0f, 0.5f, 0.0f));
  ASSERT_TRUE(scenes->registerScene(sceneName, scene));
  auto runtime = scenes->findRuntimeForSceneId(scene->id());
  ASSERT_NE(runtime, nullptr);

  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, scene->id(),
                 std::vector<std::string>{b->id(), a->id()},
                 PhSelectOp::Replace);
  PhPropertyModel model;
  model.setSelection(selection.current());

  EXPECT_FALSE(channelMixed(model, "position", "x"));
  EXPECT_TRUE(channelMixed(model, "position", "y"));
  EXPECT_TRUE(channelMixed(model, "eulerAngles", "y"));
  EXPECT_FALSE(channelMixed(model, "eulerAngles", "x"));

  model.setTransformProperty("position", QVariantMap{{"x", 9.0}});
  runtime->flush();
  EXPECT_EQ(a->transform().position(), PhVector3f(9.0f, 2.0f, 3.0f));
  EXPECT_EQ(b->transform().position(), PhVector3f(9.0f, 5.0f, 3.0f));

  scenes->unregisterScene(sceneName);
}

TEST_F(PhPropertyEditsTest, SelectedNodesShareATag) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);
  constexpr auto sceneName = "property-tag-test";
  auto scene = std::make_shared<PhScene3d>();
  auto *a = scene->createNode("A");
  auto *b = scene->createNode("B");
  auto *c = scene->createNode("C");
  a->setTag("goal");
  b->setTag("obstacle");
  c->setTag("obstacle");
  ASSERT_TRUE(scenes->registerScene(sceneName, scene));
  auto runtime = scenes->findRuntimeForSceneId(scene->id());
  ASSERT_NE(runtime, nullptr);

  PhPropertyModel model;
  PhSelectionModel selection;
  QObject::connect(
      &model, &PhPropertyModel::nodesRequested, &selection,
      [&](const std::string &sceneId, const std::vector<std::string> &ids) {
        selection.pick(PhSelectionModel::Kind::Node, sceneId, ids,
                       PhSelectOp::Replace);
      });
  selection.pick(PhSelectionModel::Kind::Node, scene->id(),
                 std::vector<std::string>{b->id(), a->id()},
                 PhSelectOp::Replace);
  model.setSelection(selection.current());
  EXPECT_EQ(model.headerTag(), "goal");
  EXPECT_TRUE(model.headerTagMixed());
  const QVariantList tags = model.sceneTags();
  ASSERT_EQ(tags.size(), 2);
  EXPECT_EQ(tags[0].toMap(), (QVariantMap{{"tag", "goal"}, {"count", 1}}));
  EXPECT_EQ(tags[1].toMap(), (QVariantMap{{"tag", "obstacle"}, {"count", 2}}));

  model.setHeaderTag("obstacle");
  EXPECT_TRUE(pumpUntil([&] { return !model.headerTagMixed(); }));
  EXPECT_EQ(model.headerTag(), "obstacle");
  EXPECT_EQ(a->tag(), "obstacle");
  EXPECT_EQ(b->tag(), "obstacle");

  model.selectTagged("obstacle");
  EXPECT_EQ(selection.current().objectIds().size(), 3);
  EXPECT_EQ(selection.activeId(), a->id()) << "the one that was looked at";

  scenes->unregisterScene(sceneName);
}

// What a model used as one part has there is its file's; the values are a
// person's to set.
TEST_F(PhPropertyEditsTest, APartOfAModelKeepsItsNameAndItsComponents) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);
  constexpr auto sceneName = "property-model-part-test";
  auto scene = std::make_shared<PhScene3d>();
  auto *node = scene->createNode("Hand");
  node->setFlags(static_cast<uint32_t>(PhNodeFlag::OfModel));
  const auto made = std::make_shared<PhTickingComponent3d>();
  made->setFlag(PhComponentFlag::OfModel);
  node->addComponent(made);
  node->addComponent(std::make_shared<PhTickingComponent3d>());
  ASSERT_TRUE(scenes->registerScene(sceneName, scene));
  auto runtime = scenes->findRuntimeForSceneId(scene->id());
  ASSERT_NE(runtime, nullptr);

  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, scene->id(),
                 std::vector<std::string>{node->id()}, PhSelectOp::Replace);
  PhPropertyModel model;
  model.setSelection(selection.current());
  EXPECT_FALSE(model.headerNameEditable());
  EXPECT_FALSE(model.headerLocked());
  model.setTransformProperty("position", QVariantMap{{"x", 9.0}});
  model.moveComponentBy(0, 1);
  model.removeComponentAt(0);
  runtime->flush();
  EXPECT_FLOAT_EQ(node->transform().position().x(), 9.0f);
  ASSERT_EQ(node->componentCount(), 2u);
  EXPECT_TRUE(node->nodeComponents()[0]->hasFlag(PhComponentFlag::OfModel));
  model.removeComponentAt(1);
  runtime->flush();
  EXPECT_EQ(node->componentCount(), 1u);

  scenes->unregisterScene(sceneName);
}

// Turning about Y in quarter turns -- projectors set round a room -- reads
// back as it was typed: Y 180 is not shown as X 180, Z 180, and Y 90 is no
// lock (the lock is at X 90, looking straight up or down).
TEST_F(PhPropertyEditsTest, RotationAnglesStayAsTyped) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);
  constexpr auto sceneName = "property-rotation-test";
  auto scene = std::make_shared<PhScene3d>();
  auto *a = scene->createNode("A");
  auto *b = scene->createNode("B");
  auto *c = scene->createNode("C");
  c->transform().setRotation(
      PhQuaternionf(PhVector3f::UnitY(), std::numbers::pi_v<float> / 2));
  ASSERT_TRUE(scenes->registerScene(sceneName, scene));
  auto runtime = scenes->findRuntimeForSceneId(scene->id());
  ASSERT_NE(runtime, nullptr);

  PhSelectionModel selection;
  PhPropertyModel model;
  auto select = [&](PhNode3d *node) {
    selection.pick(PhSelectionModel::Kind::Node, scene->id(),
                   std::vector<std::string>{node->id()}, PhSelectOp::Replace);
    model.setSelection(selection.current());
  };
  auto expectShown = [&](float x, float y, float z) {
    const QVariantMap shown = transformValue(model, "eulerAngles");
    EXPECT_NEAR(shown.value("x").toFloat(), x, 1e-3f);
    EXPECT_NEAR(shown.value("y").toFloat(), y, 1e-3f);
    EXPECT_NEAR(shown.value("z").toFloat(), z, 1e-3f);
  };
  auto turn = [&](const char *axis, float degrees) {
    model.setTransformProperty("eulerAngles", QVariantMap{{axis, degrees}});
  };

  // Never edited here: read from the rotation alone.
  select(c);
  expectShown(0.0f, 90.0f, 0.0f);

  for (const float y : {90.0f, 180.0f, 270.0f}) {
    select(a);
    turn("y", y);
    runtime->flush();
    EXPECT_TRUE(a->transform().rotation().isApprox(
        PhQuaternionf(PhVector3f::UnitY(), y * std::numbers::pi_v<float> / 180),
        1e-5f))
        << y;
    // Away and back: the rotation is read anew, and still shows as typed.
    select(b);
    select(a);
    expectShown(0.0f, y, 0.0f);
  }

  // Another channel after: Y keeps its 270, not a 180-off equivalent.
  turn("x", 30.0f);
  runtime->flush();
  select(b);
  select(a);
  expectShown(30.0f, 270.0f, 0.0f);
  // Kept on the node, so it is saved with the scene and opens as typed.
  EXPECT_EQ(a->eulerHint(), PhVector3f(30.0f, 270.0f, 0.0f));

  scenes->unregisterScene(sceneName);
}

// The rotation and the angles it was typed as go back together, in one step.
TEST_F(PhPropertyEditsTest, UndoingARotationTakesItsAnglesBack) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);
  constexpr auto sceneName = "property-rotation-undo-test";
  auto scene = std::make_shared<PhScene3d>();
  auto *a = scene->createNode("A");
  ASSERT_TRUE(scenes->registerScene(sceneName, scene));
  auto runtime = scenes->findRuntimeForSceneId(scene->id());
  ASSERT_NE(runtime, nullptr);
  auto *commands = PhEngine::instance().findSubsystem<PhCommandServer>();
  ASSERT_NE(commands, nullptr);

  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, scene->id(),
                 std::vector<std::string>{a->id()}, PhSelectOp::Replace);
  PhPropertyModel model;
  model.setCommandServer(commands);
  model.setSelection(selection.current());

  model.setTransformProperty("eulerAngles", QVariantMap{{"y", 180.0}});
  runtime->flush();
  model.setTransformProperty("eulerAngles", QVariantMap{{"y", 270.0}});
  runtime->flush();
  EXPECT_EQ(a->eulerHint(), PhVector3f(0.0f, 270.0f, 0.0f));

  commands->undo();
  runtime->flush();
  EXPECT_EQ(a->eulerHint(), PhVector3f(0.0f, 180.0f, 0.0f));
  EXPECT_TRUE(a->transform().rotation().isApprox(
      PhQuaternionf(PhVector3f::UnitY(), std::numbers::pi_v<float>), 1e-5f));

  scenes->unregisterScene(sceneName);
}

// An expression typed in the panel goes on every selected object, keeps the
// objects it names by id and shows them by name, and says what it comes to.
TEST_F(PhPropertyEditsTest, AnExpressionIsSetFromTheRow) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  auto *commands = PhEngine::instance().findSubsystem<PhCommandServer>();
  constexpr auto sceneName = "property-expression-test";
  auto scene = std::make_shared<PhScene3d>();
  auto *slider = scene->createNode("Slider");
  auto *a = scene->createNode("A");
  auto *b = scene->createNode("B");
  slider->transform().setPosition({3.0f, 0.0f, 0.0f});
  a->transform().setPosition({1.0f, 0.0f, 0.0f});
  a->addComponent(std::make_shared<PhLightComponent3d>());
  ASSERT_TRUE(scenes->registerScene(sceneName, scene));
  auto runtime = scenes->findRuntimeForSceneId(scene->id());
  runtime->setThreaded(true);
  const auto onScene = [&](auto &&act) {
    runtime->runTaskSync([&](PhScene &) { act(); });
  };
  const auto count = [&](PhNode3d *node) {
    size_t found = 0;
    onScene([&] { found = PhObjectExpressions::of(*node).size(); });
    return found;
  };
  {
    PhSelectionModel selection;
    selection.pick(PhSelectionModel::Kind::Node, scene->id(),
                   std::vector<std::string>{a->id(), b->id()},
                   PhSelectOp::Replace);
    PhPropertyModel model;
    model.setCommandServer(commands);
    model.setSelection(selection.current());
    model.setExpression("node", -1, "position.x", "@Slider.position.x * 2");
    EXPECT_EQ(count(a), 1u);
    EXPECT_EQ(count(b), 1u);
    onScene([&] { commands->undo(); });
    EXPECT_EQ(count(a) + count(b), 0u);
    onScene([&] { commands->redo(); });
  }
  {
    PhPropertyModel model;
    model.setCommandServer(commands);
    model.setNodeId(scene->id(), a->id());
    const auto formula = [](const QVariant &row) {
      const auto list = row.toMap().value("expressions").toList();
      return list.isEmpty() ? QVariantMap() : list[0].toMap();
    };
    const auto position = [&]() -> QVariantMap {
      for (const QVariant &row : model.transformRows())
        if (row.toMap().value("name") == "position")
          return formula(row);
      return {};
    };
    ASSERT_TRUE(pumpUntil([&] { return position()["result"] == "6"; }));
    EXPECT_EQ(position()["text"], "@Slider.position.x * 2");
    EXPECT_EQ(position()["part"], "X");
    EXPECT_FALSE(position()["driving"].toBool());

    model.setExpression("component", 0, "intensity", "@Nobody.size");
    ASSERT_TRUE(pumpUntil([&] {
      for (const QVariant &component : model.components())
        for (const QVariant &row :
             component.toMap().value("properties").toList())
          if (formula(row)["error"].toString().contains("Nobody"))
            return true;
      return false;
    }));

    // While it plays the row follows what drives it.
    onScene([&] { scene->start(); });
    EXPECT_TRUE(pumpUntil([&] {
      return formula(model.liveRows().value("node:position"))["driving"]
          .toBool();
    }));
    onScene([&] { scene->stop(); });
    onScene([&] { EXPECT_FLOAT_EQ(a->transform().position().x(), 1.0f); });
    model.setExpression("node", -1, "position.x", "");
    EXPECT_EQ(count(a), 0u);
  }
  commands->clear();
  runtime->setThreaded(false);
  scenes->unregisterScene(sceneName);
}

// A reference copied from one row links another to it from that one's menu, and
// from then on the row follows, though nothing plays.
TEST_F(PhPropertyEditsTest, ACopiedReferenceLinksAnotherRow) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  auto *commands = PhEngine::instance().findSubsystem<PhCommandServer>();
  constexpr auto sceneName = "property-link-test";
  auto scene = std::make_shared<PhScene3d>();
  auto *slider = scene->createNode("Slider");
  auto *a = scene->createNode("A");
  slider->transform().setPosition({3.0f, 0.0f, 0.0f});
  ASSERT_TRUE(scenes->registerScene(sceneName, scene));
  auto runtime = scenes->findRuntimeForSceneId(scene->id());
  runtime->setThreaded(true);
  const auto onScene = [&](auto &&act) {
    runtime->runTaskSync([&](PhScene &) { act(); });
  };
  // Picks "Title > part" in the menu of the row; whether it was there.
  const auto pick = [&](PhPropertyModel &model, bool editable,
                        const QString &title, const QString &part) {
    model.showPropertyMenu("node", -1, "position", editable);
    bool found = false;
    for (QWidget *widget : QApplication::topLevelWidgets()) {
      auto *menu = qobject_cast<QMenu *>(widget);
      if (!menu || !menu->isVisible())
        continue;
      for (QAction *action : menu->actions())
        if (action->text() == title && action->menu())
          for (QAction *each : action->menu()->actions())
            if (each->text() == part && !found) {
              found = true;
              each->trigger();
            }
      menu->close();
    }
    QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
    return found;
  };
  {
    PhPropertyModel model;
    model.setCommandServer(commands);
    model.setNodeId(scene->id(), slider->id());
    ASSERT_TRUE(pick(model, false, "Copy Reference", "X"))
        << "also of one that cannot be set";
    model.setNodeId(scene->id(), a->id());
    ASSERT_TRUE(pick(model, true, "Link to @Slider.position.x", "Y"));
    onScene([&] { EXPECT_FLOAT_EQ(a->transform().position().y(), 3.0f); });

    const auto row = [&] {
      const QVariant live = model.liveRows().value("node:position");
      if (live.isValid())
        return live.toMap();
      for (const QVariant &each : model.transformRows())
        if (each.toMap().value("name") == "position")
          return each.toMap();
      return QVariantMap();
    };
    const auto yIs = [&](double y) {
      return pumpUntil(
          [&] { return row()["value"].toMap()["y"].toDouble() == y; });
    };
    ASSERT_TRUE(yIs(3.0));
    const QVariantMap entry = row()["expressions"].toList()[0].toMap();
    EXPECT_TRUE(entry["link"].toBool());
    EXPECT_EQ(entry["text"], "@Slider.position.x");
    EXPECT_EQ(entry["part"], "Y");
    onScene([&] { slider->transform().setPosition({5.0f, 0.0f, 0.0f}); });
    EXPECT_TRUE(yIs(5.0));

    onScene([&] { commands->undo(); });
    onScene([&] {
      EXPECT_FLOAT_EQ(a->transform().position().y(), 0.0f);
      EXPECT_TRUE(PhObjectExpressions::of(*a).empty());
    });
  }
  commands->clear();
  runtime->setThreaded(false);
  scenes->unregisterScene(sceneName);
}

// Where a layout has a layer is shown, and no edit of it is taken; taken out of
// the layout, the layer is where it was, and is edited as before.
TEST_F(PhPropertyEditsTest, ALayoutsPlaceIsShownAndNotEdited) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);
  constexpr auto sceneName = "property-layout-test";
  auto scene = std::make_shared<PhSceneComposite>();
  auto *row = scene->createLayer("Row");
  row->setSize({200.0f, 100.0f});
  auto layout = std::make_shared<PhLayoutLayerComponent>();
  layout->setPadding({0.0f, 0.0f});
  row->addComponent(layout);
  auto *child = row->createChild("Child");
  child->setSize({30.0f, 40.0f});
  child->setPosition({5.0f, 6.0f});
  ASSERT_TRUE(scenes->registerScene(sceneName, scene));
  auto runtime = scenes->findRuntimeForSceneId(scene->id());
  ASSERT_NE(runtime, nullptr);
  auto *commands = PhEngine::instance().findSubsystem<PhCommandServer>();
  ASSERT_NE(commands, nullptr);
  scene->load();
  runtime->update();

  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, scene->id(),
                 std::vector<std::string>{child->id()}, PhSelectOp::Replace);
  PhPropertyModel model;
  model.setCommandServer(commands);
  model.setSelection(selection.current());
  const auto size = [&] { return rowNamed(model.transformRows(), "size"); };
  EXPECT_TRUE(size().value("decided").toBool());
  EXPECT_FLOAT_EQ(size().value("value").toMap().value("x").toFloat(), 200.0f);
  EXPECT_TRUE(
      rowNamed(model.transformRows(), "position").value("decided").toBool());
  EXPECT_FALSE(
      rowNamed(model.transformRows(), "rotation").value("decided").toBool());

  const QVariantMap wanted{{"x", 77.0}, {"y", 88.0}};
  model.setTransformProperty("size", wanted);
  runtime->flush();
  runtime->update();
  EXPECT_EQ(child->ownSize(), PhVector2f(30.0f, 40.0f));

  layout->setEnabled(false);
  runtime->update();
  model.setTransformProperty("size", wanted);
  runtime->flush();
  runtime->update();
  EXPECT_EQ(child->size(), PhVector2f(77.0f, 88.0f));
  EXPECT_EQ(child->position(), PhVector2f(5.0f, 6.0f));

  commands->clear();
  scenes->unregisterScene(sceneName);
}

// Adding or removing a component with several selected does it to each, as one
// step to undo; a node that cannot take it is left out.
TEST_F(PhPropertyEditsTest, AComponentGoesOnEverySelectedNodeThatTakesIt) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);
  constexpr auto sceneName = "property-multi-component-test";
  auto scene = std::make_shared<PhSceneComposite>();
  auto *a = scene->createLayer("A");
  auto *b = scene->createLayer("B");
  auto *c = scene->createLayer("C");
  ASSERT_TRUE(a && b && c);
  // Guide is one to a node: A already has one.
  a->addComponent(std::make_shared<PhGuideLayerComponent>());
  c->setLocked(true);
  ASSERT_TRUE(scenes->registerScene(sceneName, scene));
  auto runtime = scenes->findRuntimeForSceneId(scene->id());
  ASSERT_NE(runtime, nullptr);
  auto *commands = PhEngine::instance().findSubsystem<PhCommandServer>();
  ASSERT_NE(commands, nullptr);

  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, scene->id(),
                 std::vector<std::string>{a->id(), c->id(), b->id()},
                 PhSelectOp::Replace);
  ASSERT_EQ(selection.current().activeId(), b->id());
  PhPropertyModel model;
  model.setCommandServer(commands);
  model.setSelection(selection.current());

  const auto guides = [](PhLayer *node) {
    size_t n = 0;
    for (auto *component : node->allComponents())
      n += dynamic_cast<PhGuideLayerComponent *>(component) != nullptr;
    return n;
  };
  model.addComponent("GuideLayerComponent");
  runtime->flush();
  EXPECT_EQ(guides(a), 1u) << "it already had the one it may have";
  EXPECT_EQ(guides(b), 1u);
  EXPECT_EQ(guides(c), 0u) << "locked";

  commands->undo();
  EXPECT_EQ(guides(b), 0u) << "one step";
  EXPECT_EQ(guides(a), 1u);
  commands->redo();
  ASSERT_EQ(guides(b), 1u);

  // B's guide, and A's of the same type with it.
  model.removeComponentAt(0);
  runtime->flush();
  EXPECT_EQ(guides(a), 0u);
  EXPECT_EQ(guides(b), 0u);

  scenes->unregisterScene(sceneName);
}

// Add Component brings what the new one is drawn with, as New does, on every
// selected node and as one step to undo.
TEST_F(PhPropertyEditsTest, AnAddedComponentBringsItsCompanions) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);
  constexpr auto sceneName = "property-companions-test";
  auto scene = std::make_shared<PhScene3d>();
  auto *a = scene->createNode("A");
  auto *b = scene->createNode("B");
  // B has a mesh of its own already.
  b->addComponent(std::make_shared<PhMeshComponent3d>());
  auto *own = b->getComponent<PhMeshComponent3d>();
  ASSERT_TRUE(scenes->registerScene(sceneName, scene));
  auto runtime = scenes->findRuntimeForSceneId(scene->id());
  ASSERT_NE(runtime, nullptr);
  auto *commands = PhEngine::instance().findSubsystem<PhCommandServer>();
  ASSERT_NE(commands, nullptr);

  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, scene->id(),
                 std::vector<std::string>{a->id(), b->id()},
                 PhSelectOp::Replace);
  PhPropertyModel model;
  model.setCommandServer(commands);
  model.setSelection(selection.current());

  model.addComponent("TubeComponent3d");
  runtime->flush();
  EXPECT_EQ(a->componentCount(), 3u);
  EXPECT_TRUE(a->getComponent<PhMeshComponent3d>());
  auto *renderer = a->getComponent<PhMeshRendererComponent3d>();
  ASSERT_TRUE(renderer);
  EXPECT_EQ(renderer->materials().size(), 1u) << "or it would not be seen";
  EXPECT_EQ(b->componentCount(), 2u) << "it has a mesh, drawn or not";
  EXPECT_EQ(b->getComponent<PhMeshComponent3d>(), own);

  commands->undo();
  EXPECT_EQ(a->componentCount(), 0u) << "one step";
  EXPECT_EQ(b->componentCount(), 1u);

  scenes->unregisterScene(sceneName);
}

int main(int argc, char **argv) {
  // Not GTest::gtest_main: the refreshes under test here arrive as queued
  // connections, and without a QCoreApplication processEvents() delivers
  // nothing -- every such test would "fail" for a reason that is not the code.
  // One with widgets, for the menu of a row; it needs no display.
  qputenv("QT_QPA_PLATFORM", "offscreen");
  QApplication app(argc, argv);
  ::testing::InitGoogleTest(&argc, argv);
  return RUN_ALL_TESTS();
}

namespace {
// A node with a model asset row the way a plugin's model node has one: its
// choices from PhMeta::OptionsMethod, its own label.
class ModelRowsNode : public PhGraphNode {
public:
  PhRef<PhAiModelResource> asset;
  PhRef<PhAiModelResource> modelAsset() const { return asset; }
  void setModelAsset(PhRef<PhAiModelResource> value) { asset = value; }
  std::string modelAssetOptions() const { return "\tDefault (the setting)"; }
};
} // namespace

PH_REGISTRATION {
  PhType<PhTickingComponent3d>("TickingTestComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .readOnlyProperty("ticks", &PhTickingComponent3d::ticks)
      .property("position", &PhTickingComponent3d::position,
                &PhTickingComponent3d::setPosition)
      .meta(PhMeta::Transient)
      .property("kept", &PhTickingComponent3d::position,
                &PhTickingComponent3d::setPosition);
  PhType<ModelRowsNode>("ModelRowsTestNode")
      .module("SceneGraph")
      .constructor<>()
      .base<PhGraphNode>()
      .method("modelAssetOptions", &ModelRowsNode::modelAssetOptions)
      .meta(PhMeta::ReadOnly)
      .property("modelAsset", &ModelRowsNode::modelAsset,
                &ModelRowsNode::setModelAsset)
      .meta(PhMeta::OptionsMethod, "modelAssetOptions")
      .meta(PhMeta::Label, "model");
}

// A model asset row says what its empty value runs instead of "None", lists
// only what fits, and goes by its own label.
TEST(PhPropertyEdits, AModelAssetRowSaysWhatItsDefaultIs) {
  ModelRowsNode node;
  for (const QVariantList &rows :
       {phGraphNodeProperties(&node),
        phReflectedPropertiesFor(describeSceneObject(node))}) {
    const QVariantMap row = rowNamed(rows, "modelAsset");
    EXPECT_EQ(row.value("typeName").toString(), "ref");
    EXPECT_EQ(row.value("meta").toMap().value("label").toString(), "model");
    EXPECT_TRUE(row.value("emptyName").toString().startsWith("Default"))
        << row.value("emptyName").toString().toStdString();
    EXPECT_TRUE(row.contains("candidateIds"));
  }
}

// A model's materials are there by their names, each to choose another in
// place of, or to drop it there.
TEST_F(PhPropertyEditsTest, AModelsMaterialsHaveRows) {
  const auto path =
      std::filesystem::temp_directory_path() / "PhPropertyEditsModel.obj";
  std::ofstream(path) << "v 0 0 0\nv 1 0 0\nv 0 1 0\nf 1 2 3\n";
  auto model = std::make_shared<PhSceneContainer3dResource>();
  ASSERT_TRUE(model->loadSource(path.string()));
  std::filesystem::remove(path);
  const auto node = PhModelComponent3d::place(model);
  ASSERT_NE(node, nullptr);
  auto &part = *node->getComponent<PhModelComponent3d>();
  const auto shown = [&] {
    for (const QVariant &row : phReflectedPropertiesFor(
             &part, PhTypeRegistry::getType<PhModelComponent3d>()))
      if (row.toMap()["name"].toString().startsWith("member:materials/"))
        return row.toMap();
    return QVariantMap();
  };
  const auto apply = [&](const std::optional<PhScenePropertyEdit> &edit) {
    return edit && part.setProperty(edit->name, edit->value);
  };
  ASSERT_FALSE(shown().isEmpty());
  EXPECT_EQ(shown()["typeName"].toString(), "ref");
  EXPECT_EQ(shown()["refTypeName"].toString(), "Material3dResource");
  EXPECT_EQ(shown()["emptyName"].toString(), "The model's own");

  auto &server = PhEngine::instance().getSubsystem<PhResourceServer>();
  const auto gold = server.create<PhLitMaterial3dResource>("model-row");
  gold->setName("Gold");
  const std::string name = shown()["name"].toString().toStdString();
  ASSERT_TRUE(apply(phMakeRefEdit(&part, name, gold->id(), gold)));
  EXPECT_EQ(shown()["valueName"].toString(), "Gold");
  EXPECT_EQ(
      node->getComponentInChildren<PhMeshRendererComponent3d>()->getMaterialAt(
          0),
      gold);
  const auto texture = server.create<PhImageTextureResource>("model-row-no");
  EXPECT_FALSE(phMakeRefEdit(&part, name, texture->id(), texture));
  ASSERT_TRUE(apply(phMakeRefEdit(&part, name, "", nullptr)));
  EXPECT_NE(
      node->getComponentInChildren<PhMeshRendererComponent3d>()->getMaterialAt(
          0),
      gold);
  server.destroy("model-row");
  server.destroy("model-row-no");
}

// What a Lottie file leaves open: a gradient has the gradient's editor, and a
// picture is chosen among the textures, or dropped there.
TEST_F(PhPropertyEditsTest, ALottiesGradientsAndPicturesHaveRows) {
  const auto path =
      std::filesystem::temp_directory_path() / "PhPropertyEditsLottie.json";
  std::ofstream(path)
      << R"({"v":"5.9.0","fr":30,"ip":0,"op":60,"w":100,"h":100,"assets":[)"
         R"({"id":"p","w":8,"h":8,"u":"","p":"no.png","e":0,"sid":"logo"}],)"
         R"("layers":[{"ty":2,"refId":"p","ip":0,"op":60,"st":0,"ks":{}},)"
         R"({"ty":4,"ip":0,"op":60,"st":0,"ks":{},"shapes":[{"ty":"gf",)"
         R"("t":1,"o":{"k":100},"s":{"k":[0,0]},"e":{"k":[100,0]},"g":)"
         R"({"p":2,"k":{"a":0,"k":[0,1,0,0,1,0,0,1]},"sid":"sky"}}]}]})";
  auto animation = std::make_shared<PhLottieResource>();
  animation->loadSource(path.string());
  animation->load();
  std::filesystem::remove(path);
  PhLottieLayerComponent lottie;
  lottie.setAnimation(PhRef<PhLottieResource>(animation));
  const auto row = [&](const char *name) {
    return rowNamed(
        phReflectedPropertiesFor(
            &lottie, PhTypeRegistry::getType<PhLottieLayerComponent>()),
        name);
  };
  const auto apply = [&](const std::optional<PhScenePropertyEdit> &edit) {
    return edit && lottie.setProperty(edit->name, edit->value);
  };
  QVariantMap sky = row("member:values/sky");
  EXPECT_EQ(sky["typeName"].toString(), "Gradient");
  QVariantList stops = sky["value"].toMap()["stops"].toList();
  ASSERT_EQ(stops.size(), 2);
  EXPECT_DOUBLE_EQ(stops[1].toMap()["color"].toMap()["b"].toDouble(), 1.0);
  stops.append(QVariantMap{
      {"position", 0.5},
      {"color", QVariantMap{{"r", 0.0}, {"g", 1.0}, {"b", 0.0}, {"a", 0.5}}}});
  ASSERT_TRUE(apply(phMakeValueEdit(&lottie, "member:values/sky",
                                    QVariantMap{{"stops", stops}})));
  stops = row("member:values/sky")["value"].toMap()["stops"].toList();
  ASSERT_EQ(stops.size(), 3);
  EXPECT_DOUBLE_EQ(stops[1].toMap()["color"].toMap()["a"].toDouble(), 0.5);
  EXPECT_FALSE(phMakeValueEdit(&lottie, "member:values/sky", "red"));
  ASSERT_TRUE(apply(phMakeValueEdit(&lottie, "member:values/sky", {})));
  EXPECT_EQ(row("member:values/sky")["value"].toMap()["stops"].toList().size(),
            2);

  EXPECT_EQ(row("member:values/logo")["typeName"].toString(), "ref");
  EXPECT_EQ(row("member:values/logo")["refTypeName"].toString(),
            "TextureResource");
  EXPECT_EQ(row("member:values/logo")["emptyName"].toString(),
            "The file's own");
  auto &server = PhEngine::instance().getSubsystem<PhResourceServer>();
  const auto texture = server.create<PhImageTextureResource>("lottie-row");
  texture->setName("Photo");
  ASSERT_TRUE(apply(
      phMakeRefEdit(&lottie, "member:values/logo", texture->id(), texture)));
  EXPECT_EQ(row("member:values/logo")["value"].toString(), "lottie-row");
  EXPECT_EQ(row("member:values/logo")["valueName"].toString(), "Photo");
  // How it is put there is the next row, as long as there is one.
  const auto rows = phReflectedPropertiesFor(
      &lottie, PhTypeRegistry::getType<PhLottieLayerComponent>());
  qsizetype logo = 0;
  while (logo < rows.size() &&
         rows[logo].toMap()["name"].toString() != "member:values/logo")
    ++logo;
  ASSERT_LT(logo + 1, rows.size());
  const QVariantMap fit = rows[logo + 1].toMap();
  EXPECT_EQ(fit["name"].toString(), "member:pictureFits/logo");
  EXPECT_EQ(fit["value"].toString(), "Fit");
  EXPECT_EQ(fit["options"].toList().size(), 3);
  ASSERT_TRUE(
      apply(phMakeValueEdit(&lottie, "member:pictureFits/logo", "Fill")));
  EXPECT_EQ(row("member:pictureFits/logo")["value"].toString(), "Fill");
  // Nothing else goes there, nor a texture where no picture is.
  EXPECT_FALSE(
      phMakeRefEdit(&lottie, "member:values/logo", animation->id(), animation));
  EXPECT_FALSE(
      phMakeRefEdit(&lottie, "member:values/sky", texture->id(), texture));
  ASSERT_TRUE(apply(phMakeRefEdit(&lottie, "member:values/logo", "", nullptr)));
  EXPECT_EQ(row("member:values/logo")["value"].toString(), "");
  EXPECT_TRUE(row("member:pictureFits/logo").isEmpty());
  server.destroy("lottie-row");
}

// ⚠️ A colour or vector edit brings only the channels that changed: the others
// stay the graph's own until the material has said one.
TEST_F(PhPropertyEditsTest, AGraphMaterialHasARowForEachValueOfItsGraph) {
  namespace fs = std::filesystem;
  const fs::path root = fs::temp_directory_path() / "PhGraphMaterialRows";
  const fs::path before = PhFilePath::projectRoot();
  fs::remove_all(root);
  fs::create_directories(root);
  PhFilePath::setProjectRoot(root);
  auto &providers = PhEngine::instance().getSubsystem<PhProviderServer>();
  while (!providers.getNames("shaderGraph").empty())
    providers.remove("shaderGraph", providers.getNames("shaderGraph").front());
  providers.add<PhShaderGraphCompiler>(std::make_shared<FakeShaderCompiler>());
  auto graph = std::make_shared<PhShaderGraphResource>();
  graph->setModel(PhArchive::object());
  ASSERT_TRUE(graph->waitBuilt(std::chrono::seconds(10)));
  ASSERT_TRUE(graph->program()) << graph->status().message;

  auto material = std::make_shared<PhGraphMaterial3dResource>();
  material->setGraph(PhRef<PhShaderGraphResource>(graph));
  const auto value = [&](const char *row) {
    return rowNamed(phResourceProperties(material.get()), row).value("value");
  };
  EXPECT_DOUBLE_EQ(value("member:values/wear").toDouble(), 0.125);
  EXPECT_DOUBLE_EQ(value("member:values/tint").toMap()["g"].toDouble(), 0.5);
  EXPECT_DOUBLE_EQ(value("member:values/offset").toMap()["y"].toDouble(), 2.0);

  PhPropertyModel model;
  model.setResource(material);
  model.setResourceProperty("member:values/offset", QVariantMap{{"x", 5.0}});
  EXPECT_DOUBLE_EQ(value("member:values/offset").toMap()["x"].toDouble(), 5.0);
  EXPECT_DOUBLE_EQ(value("member:values/offset").toMap()["y"].toDouble(), 2.0);
  model.setResourceProperty("member:values/offset", QVariantMap{{"y", 7.0}});
  EXPECT_DOUBLE_EQ(value("member:values/offset").toMap()["x"].toDouble(), 5.0);
  model.setResourceProperty("member:values/wear", 0.75);
  EXPECT_DOUBLE_EQ(value("member:values/wear").toDouble(), 0.75);

  providers.remove("shaderGraph", "fake");
  PhFilePath::setProjectRoot(before);
  fs::remove_all(root);
}

// What they start with is edited while nothing plays, and what they are now
// while something does.
// A model that offers versions of itself, as a USD file does.
class VariantsModel : public PhSceneContainer3dResource {
public:
  class Codec : public Ph3dCodecInterface {
  public:
    const char *name() const override { return "variants"; }
    const std::vector<std::string> &extensions() const override {
      static const std::vector<std::string> none;
      return none;
    }
    bool decode(const std::string &, Ph3dDecodeResult &out,
                const Ph3dDecodeParams &) const override {
      out.variantSets = {
          {"/Car{look}", "look", "Car", {"blue", "red"}, "blue", "blue"}};
      return true;
    }
  };
  mutable Codec codec;

protected:
  Ph3dCodecInterface *codecFor(const std::string &) const override {
    return &codec;
  }
};

PH_REGISTRATION {
  PhType<VariantsModel>("VariantsTestModel")
      .module("Test")
      .base<PhSceneContainer3dResource>();
}

TEST_F(PhPropertyEditsTest, AModelsVariantsAreChosenFromAList) {
  auto car = std::make_shared<VariantsModel>();
  ASSERT_TRUE(car->loadSource("car"));
  const auto row = [&] {
    return rowNamed(phResourceProperties(car.get()),
                    "member:variants//Car{look}");
  };
  EXPECT_EQ(row()["label"].toString(), "look");
  EXPECT_EQ(row()["typeName"].toString(), "stringOptions");
  EXPECT_EQ(row()["options"].toStringList(), (QStringList{"", "blue", "red"}));
  EXPECT_EQ(row()["value"].toString(), "");

  PhPropertyModel model;
  model.setResource(car);
  model.setResourceProperty("member:variants//Car{look}", "red");
  EXPECT_EQ(row()["value"].toString(), "red");
  EXPECT_EQ(car->variants().at("/Car{look}").toString(), "red");
  model.setResourceProperty("member:variants//Car{look}", "");
  EXPECT_TRUE(car->variants().empty());
}

TEST_F(PhPropertyEditsTest, VariablesHaveARowEach) {
  auto show = std::make_shared<PhVariablesResource>();
  show->setVariables({"level (number 0..1) = 0.5: of everything",
                      "tint (color) = [1, 0.5, 0.25]"});
  const auto row = [&](const char *name) {
    return rowNamed(phResourceProperties(show.get()), name);
  };
  EXPECT_DOUBLE_EQ(row("member:values/level")["value"].toDouble(), 0.5);
  const QVariantMap meta = row("member:values/level")["meta"].toMap();
  EXPECT_EQ(meta["widget"].toString(), "slider");
  EXPECT_DOUBLE_EQ(meta["max"].toDouble(), 1.0);
  EXPECT_TRUE(row("member:current/level").isEmpty());

  PhPropertyModel model;
  model.setResource(show);
  model.setResourceProperty("member:values/level", 0.75);
  model.setResourceProperty("member:values/tint", QVariantMap{{"b", 1.0}});
  EXPECT_DOUBLE_EQ(show->value("level").toReal(), 0.75);
  EXPECT_FLOAT_EQ(show->value("tint").getAs<PhColor>()->b, 1.0f);
  EXPECT_FLOAT_EQ(show->value("tint").getAs<PhColor>()->g, 0.5f);

  PhVariablesResource::sceneStarted();
  EXPECT_TRUE(row("member:values/level").isEmpty());
  show->fadeTo("tint", show->value("tint"), 60.0);
  model.setResourceProperty("member:current/level", 0.25);
  EXPECT_DOUBLE_EQ(row("member:current/level")["value"].toDouble(), 0.25);
  EXPECT_TRUE(show->isFading("tint")) << "the others go on as they were";
  PhVariablesResource::sceneStopped();
  EXPECT_DOUBLE_EQ(row("member:values/level")["value"].toDouble(), 0.75);

  // What one is set to is typed on the node, by its type.
  PhSetVariableNode node;
  node.setVariables(PhRef<PhVariablesResource>(show));
  node.setVariable("tint");
  const auto edit =
      phMakeValueEdit(&node, "pin:value", QVariantMap{{"r", 1.0}});
  ASSERT_TRUE(edit.has_value());
  edit->target.get()->setProperty(edit->name, edit->value);
  EXPECT_EQ(rowNamed(phGraphNodeProperties(&node), "pin:value")["typeName"]
                .toString(),
            "Color");
}

// A preset has a row for each variable it does not leave alone, and takes what
// they are now at the press of a button.
TEST_F(PhPropertyEditsTest, APresetHasARowForEachVariableAndStoresThem) {
  auto show = std::make_shared<PhVariablesResource>();
  show->setVariables({"level (number 0..1) = 0.5", "part (text) = intro"});
  auto preset = std::make_shared<PhVariablesPresetResource>();
  preset->setVariables(PhRef<PhVariablesResource>(show));
  preset->setExcluded({"part"});
  const auto row = [&](const char *name) {
    return rowNamed(phResourceProperties(preset.get()), name);
  };
  EXPECT_DOUBLE_EQ(row("member:values/level")["value"].toDouble(), 0.5);
  EXPECT_TRUE(row("member:values/part").isEmpty());

  PhPropertyModel model;
  model.setResource(preset);
  model.setResourceProperty("member:values/level", 0.75);
  EXPECT_DOUBLE_EQ(preset->value("level").toReal(), 0.75);
  QStringList actions;
  for (const QVariant &action : model.resourceActions())
    actions << action.toMap()["method"].toString();
  EXPECT_TRUE(actions.contains("store"));
  EXPECT_TRUE(actions.contains("goToNow"));
  show->setValue("level", 0.25);
  model.runResourceAction("store");
  EXPECT_DOUBLE_EQ(row("member:values/level")["value"].toDouble(), 0.25);
  show->setValue("level", 1.0);
  model.runResourceAction("goToNow");
  EXPECT_DOUBLE_EQ(show->value("level").toReal(), 0.25);

  // Places are typed one by one.
  PhMorphPresetsNode morph;
  const auto edit = phMakeListResizeEdit(&morph, "positions", true, -1);
  ASSERT_TRUE(edit.has_value());
  morph.setProperty(edit->name, edit->value);
  ASSERT_EQ(morph.positions().size(), 1u);
  const QVariantMap places =
      rowNamed(phGraphNodeProperties(&morph), "positions");
  EXPECT_EQ(places["elementKind"].toString(), "Vector2f");
  EXPECT_FALSE(places["readonly"].toBool());
  const QVariantMap presets =
      rowNamed(phGraphNodeProperties(&morph), "presets");
  EXPECT_EQ(presets["elementKind"].toString(), "ref");
  EXPECT_TRUE(presets["resizable"].toBool());
}

// A cue is an object in a list: each has rows of its own, and one member of it
// is edited at a time.
TEST_F(PhPropertyEditsTest, ACueListHasRowsForEachOfItsCues) {
  PhCueListNode node;
  const auto apply = [&](const std::optional<PhScenePropertyEdit> &edit) {
    ASSERT_TRUE(edit.has_value());
    node.setProperty(edit->name, edit->value);
  };
  apply(phMakeListResizeEdit(&node, "cues", true, -1));
  apply(phMakeListResizeEdit(&node, "cues", true, -1));
  ASSERT_EQ(node.cues().size(), 2u);
  apply(phMakeListValueEdit(
      &node, "cues", 0, QVariantMap{{"member", "name"}, {"value", "Dark"}}));
  apply(phMakeListValueEdit(&node, "cues", 1,
                            QVariantMap{{"member", "name"}, {"value", "Day"}}));
  apply(phMakeListValueEdit(
      &node, "cues", 1, QVariantMap{{"member", "duration"}, {"value", 2.5}}));
  apply(phMakeListValueEdit(
      &node, "cues", 1,
      QVariantMap{{"member", "easing"},
                  {"value", static_cast<int>(PhTweenEasing::Linear)}}));

  // A reference takes what it is for, and nothing else.
  auto preset = std::make_shared<PhVariablesPresetResource>();
  const QVariantMap to{{"member", "preset"},
                       {"ref", QString::fromStdString(preset->id())}};
  apply(phMakeListValueEdit(&node, "cues", 1, to, preset));
  EXPECT_EQ(node.cues()[1].preset.shared(), preset);
  EXPECT_FALSE(phMakeListValueEdit(&node, "cues", 1, to,
                                   std::make_shared<PhVariablesResource>()));
  EXPECT_FALSE(phMakeListValueEdit(&node, "cues", 1, to))
      << "one that is not to be found is not none";
  EXPECT_FALSE(phMakeListValueEdit(
      &node, "cues", 1, QVariantMap{{"member", "gone"}, {"value", 1}}));

  const QVariantMap list = rowNamed(phGraphNodeProperties(&node), "cues");
  EXPECT_EQ(list["elementKind"].toString(), "record");
  EXPECT_TRUE(list["resizable"].toBool());
  const QVariantList cues = list["value"].toList();
  ASSERT_EQ(cues.size(), 2);
  const QVariantList second = cues[1].toList();
  EXPECT_EQ(rowNamed(second, "name")["value"].toString(), "Day");
  EXPECT_DOUBLE_EQ(rowNamed(second, "duration")["value"].toDouble(), 2.5);
  EXPECT_EQ(rowNamed(second, "easing")["typeName"].toString(), "enum");
  EXPECT_EQ(rowNamed(second, "preset")["value"].toString().toStdString(),
            preset->id());
  EXPECT_TRUE(rowNamed(second, "wait").isEmpty())
      << "only for one the next follows";

  apply(phMakeListMoveEdit(&node, "cues", 1, 0));
  EXPECT_EQ(node.cues()[0].name, "Day");
  EXPECT_EQ(node.cues()[0].preset.shared(), preset);
  EXPECT_EQ(node.cues()[1].name, "Dark");
  EXPECT_FALSE(phMakeListMoveEdit(&node, "cues", 0, -1));
  EXPECT_FALSE(phMakeListMoveEdit(&node, "cues", 0, 2));
  apply(phMakeListValueEdit(&node, "cues", 0,
                            QVariantMap{{"member", "preset"}, {"ref", ""}}));
  EXPECT_FALSE(node.cues()[0].preset);
}

// A member that is a struct itself, held in place.
TEST_F(PhPropertyEditsTest, APlaceInABlendSpaceIsEditedByItsNumbers) {
  PhBlendSpaceResource space;
  const auto apply = [&](const std::optional<PhScenePropertyEdit> &edit) {
    ASSERT_TRUE(edit.has_value());
    space.setProperty(edit->name, edit->value);
  };
  apply(phMakeListResizeEdit(&space, "points", true, -1));
  apply(phMakeListValueEdit(
      &space, "points", 0,
      QVariantMap{{"member", "position"}, {"value", QVariantMap{{"x", 1.5}}}}));
  apply(phMakeListValueEdit(
      &space, "points", 0,
      QVariantMap{{"member", "position"}, {"value", QVariantMap{{"y", 2.0}}}}));
  ASSERT_EQ(space.points().size(), 1u);
  EXPECT_EQ(space.points()[0].position, PhVector2f(1.5f, 2.0f));

  auto *type = PhTypeRegistry::getType<PhBlendSpaceResource>();
  const QVariantMap list =
      rowNamed(phReflectedPropertiesFor(&space, type), "points");
  ASSERT_EQ(list["value"].toList().size(), 1);
  const QVariantMap place =
      rowNamed(list["value"].toList()[0].toList(), "position");
  EXPECT_EQ(place["typeName"].toString(), "Vector2f");
  EXPECT_DOUBLE_EQ(place["value"].toMap()["x"].toDouble(), 1.5);
}

// The menu of a row adds it to what the project's snapshots keep, and takes
// it away again.
TEST_F(PhPropertyEditsTest, ARowIsRememberedInSnapshots) {
  namespace fs = std::filesystem;
  const fs::path root = fs::temp_directory_path() / "PhSnapshotsRows";
  const fs::path before = PhFilePath::assetsRoot();
  fs::remove_all(root);
  fs::create_directories(root);
  PhFilePath::setAssetsRoot(root);
  auto &assets = PhEngine::instance().getSubsystem<PhAssetServer>();
  ASSERT_TRUE(assets.createAsset("SnapshotsResource", "assets://Looks.asset"));
  const auto looks = std::dynamic_pointer_cast<PhSnapshotsResource>(
      assets.openAsset("assets://Looks.asset"));
  ASSERT_TRUE(looks);

  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  auto scene = std::make_shared<PhScene3d>();
  auto *lamp = scene->createNode("Lamp");
  ASSERT_TRUE(scenes->registerScene("snapshot-rows", scene));
  {
    PhPropertyModel model;
    model.setNodeId(scene->id(), lamp->id());
    const auto pick = [&] {
      model.showPropertyMenu("node", -1, "position", true);
      bool found = false;
      for (QWidget *widget : QApplication::topLevelWidgets()) {
        auto *menu = qobject_cast<QMenu *>(widget);
        if (!menu || !menu->isVisible())
          continue;
        for (QAction *action : menu->actions())
          if (action->text() == "Remember in Snapshots" && action->menu())
            for (QAction *each : action->menu()->actions())
              if (!found && (found = each->text() == "Looks"))
                each->trigger();
        menu->close();
      }
      QCoreApplication::sendPostedEvents(nullptr, QEvent::DeferredDelete);
      return found;
    };
    ASSERT_TRUE(pick());
    EXPECT_TRUE(looks->isRemembered(lamp->id(), "position"));
    EXPECT_TRUE(assets.isAssetModified("assets://Looks.asset"));
    ASSERT_TRUE(pick());
    EXPECT_FALSE(looks->isRemembered(lamp->id(), "position"));

    // Which one its buttons are about is no edit.
    assets.saveAssets();
    PhPropertyModel panel;
    panel.setResource(looks);
    panel.setResourceProperty("selected", "Intro");
    panel.setResourceProperty("fade", 2.0);
    EXPECT_EQ(looks->selected(), "Intro");
    EXPECT_DOUBLE_EQ(looks->fade(), 2.0);
    EXPECT_FALSE(assets.isAssetModified("assets://Looks.asset"));
  }
  scenes->unregisterScene("snapshot-rows");
  PhFilePath::setAssetsRoot(before);
  fs::remove_all(root);
}

// The knob moved next sets the property, over the range it has.
TEST_F(PhPropertyEditsTest, ARowLearnsTheKnobThatIsMoved) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  auto scene = std::make_shared<PhScene3d>();
  auto *lamp = scene->createNode("Lamp");
  auto camera = std::make_shared<PhCameraComponent3d>();
  lamp->addComponent(camera);
  ASSERT_TRUE(scenes->registerScene("learn-rows", scene));
  const auto knobs = std::make_shared<PhPanelKnobs>();
  knobs->setName("Faders");
  const std::string from = "@[" + knobs->id() + "].";
  const auto wait = [] {
    QElapsedTimer timer;
    for (timer.start(); timer.elapsed() < 120;)
      QCoreApplication::processEvents(QEventLoop::AllEvents, 10);
  };
  {
    PhPropertyModel model;
    model.setNodeId(scene->id(), lamp->id());
    const auto learn = [&](const char *target, int index, const char *property,
                           const char *part, const char *knob) {
      model.learnControl(target, index, property, part, knobs);
      EXPECT_TRUE(knobs->isEnabled());
      EXPECT_TRUE(model.learning().contains("Faders"));
      wait();
      EXPECT_FALSE(model.learning().isEmpty()) << "none has moved";
      knobs->moved.name = knob;
      ++knobs->moved.count;
      wait();
      EXPECT_TRUE(model.learning().isEmpty());
      EXPECT_FALSE(knobs->isEnabled());
    };
    learn("node", -1, "position", ".y", "knob1");
    EXPECT_EQ(PhObjectExpressions::of(*lamp).at("position.y").text,
              from + "knob1");
    learn("node", -1, "active", "", "knob2");
    EXPECT_EQ(PhObjectExpressions::of(*lamp).at("active").text,
              from + "knob2 >= 0.5");
    learn("component", 0, "fieldOfView", "", "knob3");
    EXPECT_EQ(PhObjectExpressions::of(*camera).at("fieldOfView").text,
              "mix(1, 179, " + from + "knob3)");

    // Given up, by hand or by looking at something else.
    model.learnControl("node", -1, "position", ".x", knobs);
    model.stopLearning();
    EXPECT_FALSE(knobs->isEnabled());
    model.learnControl("node", -1, "position", ".x", knobs);
    model.setNodeId(scene->id(), "");
    ++knobs->moved.count;
    wait();
    EXPECT_TRUE(model.learning().isEmpty());
    EXPECT_FALSE(PhObjectExpressions::of(*lamp).contains("position.x"));
  }
  scenes->unregisterScene("learn-rows");
}

// The same on a layer, where the rows are a component's.
TEST_F(PhPropertyEditsTest, AShaderGraphLayerHasARowForEachValueOfItsGraph) {
  namespace fs = std::filesystem;
  const fs::path root = fs::temp_directory_path() / "PhShaderGraphLayerRows";
  const fs::path before = PhFilePath::projectRoot();
  fs::remove_all(root);
  fs::create_directories(root);
  PhFilePath::setProjectRoot(root);
  auto &providers = PhEngine::instance().getSubsystem<PhProviderServer>();
  while (!providers.getNames("shaderGraph").empty())
    providers.remove("shaderGraph", providers.getNames("shaderGraph").front());
  providers.add<PhShaderGraphCompiler>(std::make_shared<FakeShaderCompiler>());
  auto graph =
      PhEngine::instance()
          .getSubsystem<PhResourceServer>()
          .create<PhLayerShaderResource>("property-shader-graph-layer-graph");
  graph->setModel(PhArchive::object());
  ASSERT_TRUE(graph->waitBuilt(std::chrono::seconds(10)));
  ASSERT_TRUE(graph->program()) << graph->status().message;

  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  constexpr auto sceneName = "property-shader-graph-layer-test";
  auto scene = std::make_shared<PhSceneComposite>();
  auto *layer = scene->createLayer("Layer");
  auto component = std::make_shared<PhShaderGraphLayerComponent>();
  layer->addComponent(component);
  ASSERT_TRUE(scenes->registerScene(sceneName, scene));
  auto runtime = scenes->findRuntimeForSceneId(scene->id());
  ASSERT_NE(runtime, nullptr);
  PhSelectionModel selection;
  selection.pick(PhSelectionModel::Kind::Node, scene->id(),
                 std::vector<std::string>{layer->id()}, PhSelectOp::Replace);
  PhPropertyModel model;
  model.setCommandServer(PhEngine::instance().findSubsystem<PhCommandServer>());
  model.setSelection(selection.current());

  ASSERT_EQ(model.components().size(), 1);
  const auto value = [&](const char *row) {
    return rowNamed(model.components()[0].toMap().value("properties").toList(),
                    row)
        .value("value");
  };
  model.setRefProperty(0, "graph", QString::fromStdString(graph->id()));
  runtime->flush();
  ASSERT_EQ(component->graph().get(), graph.get()) << "chosen in its row";
  EXPECT_DOUBLE_EQ(value("member:values/wear").toDouble(), 0.125);
  EXPECT_DOUBLE_EQ(value("member:values/tint").toMap()["g"].toDouble(), 0.5);
  model.setComponentProperty(0, "member:values/wear", 0.75);
  runtime->flush();
  const auto set =
      component->values().getAs<std::map<std::string, PhVariant>>();
  ASSERT_TRUE(set && set->contains("wear"));
  EXPECT_DOUBLE_EQ(set->at("wear").toDouble(), 0.75);

  // Its buttons are declared by the class both kinds of effect derive from.
  EXPECT_FALSE(
      model.components()[0].toMap().value("actions").toList().isEmpty());
  // The graph itself is a row of the class both kinds of effect derive from;
  // the layer it is on is no row.
  const QVariantList rows =
      model.components()[0].toMap().value("properties").toList();
  EXPECT_FALSE(rowNamed(rows, "graph").isEmpty());
  EXPECT_TRUE(rowNamed(rows, "layer").isEmpty());
  model.setRefProperty(0, "graph", QString());
  runtime->flush();
  EXPECT_FALSE(component->graph());

  scenes->unregisterScene(sceneName);
  providers.remove("shaderGraph", "fake");
  PhFilePath::setProjectRoot(before);
  fs::remove_all(root);
}

// A property moved to a base has to stay on the panel: a material's
// two-sidedness is in the surface they share, a depth camera's serial in the
// camera they share.
TEST(PhResourceRows, TheyComeFromEveryClassDownToResource) {
  const auto names = [](PhResource &resource) {
    std::vector<std::string> out;
    for (const QVariant &row : phResourceProperties(&resource))
      out.push_back(row.toMap().value("name").toString().toStdString());
    return out;
  };
  const auto has = [](const std::vector<std::string> &all, const char *name) {
    return std::find(all.begin(), all.end(), name) != all.end();
  };
  PhLitMaterial3dResource material;
  const auto rows = names(material);
  EXPECT_TRUE(has(rows, "baseColor")) << "its own";
  EXPECT_TRUE(has(rows, "doubleSided")) << "the base's";
  EXPECT_FALSE(has(rows, "enabled")) << "Resource's own are not for the panel";
  EXPECT_EQ(std::count(rows.begin(), rows.end(), std::string("doubleSided")),
            1);

  PhProjectorCalibratorResource calibrator;
  const auto first = names(calibrator);
  EXPECT_TRUE(has(first, "camera"));
  EXPECT_TRUE(has(first, "printedBoard"));
  EXPECT_LT(std::find(first.begin(), first.end(), "camera"),
            std::find(first.begin(), first.end(), "printedBoard"))
      << "what it is, then what this one adds";
}

// A path to a picture offers the files there is a codec for, asked of the
// codecs and not listed by hand.
TEST(PhReflectedPropertiesTest, APictureIsPickedFromWhatACodecReads) {
  PhImageTextureResource texture;
  QString filter;
  for (const QVariant &each : phResourceProperties(&texture))
    if (const QVariantMap row = each.toMap(); row["name"] == "sourcePath")
      filter = row["meta"].toMap()["pathFilter"].toString();
  EXPECT_EQ(filter.toStdString(),
            "Images (" + PhCodecPatterns("ImageCodecInterface") + ")");
  EXPECT_TRUE(filter.contains("*.png")) << filter.toStdString();
}
