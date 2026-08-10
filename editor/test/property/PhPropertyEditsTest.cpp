#include "PhPropertyEdits.hpp"
#include "PhFakeScriptLanguage.hpp"
#include "PhPropertyModel.hpp"

#include <PhComponent3d.hpp>
#include <PhContainerInfo.hpp>
#include <PhEngine.hpp>
#include <PhPrimitiveMeshResources.hpp>
#include <PhPropertyInfo.hpp>
#include <PhScriptHost.hpp>
#include <PhScriptType.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <gtest/gtest.h>
#include <scripting/PhScriptingServer.hpp>

#include <map>
#include <memory>
#include <string>
#include <vector>

// The panel's own edits, with no panel.
//
// A list numbers its rows and a map names them, and code that assumes the first
// is silently wrong on the second: a map's container has no pushBack, and
// calling one is not an error -- it simply does nothing. Every bug in this
// corner so far has had that shape, and every one of them was found by a person
// clicking a button rather than by anything here.
namespace {

class PhPropertyEditsTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::getInstance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }

  void SetUp() override {
    server = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
    ASSERT_NE(server, nullptr);
    language = std::make_shared<FakeLanguage>();
    server->registerLanguage(language);
  }

  void TearDown() override {
    PhScriptType::undefine("Holder");
    if (server)
      server->unregisterLanguage(language->getName());
    language.reset();
  }

  // A component carrying one exported member of the given shape. The fake
  // language is the shortest way to a reflected type with a container on it.
  void declare(const char *members) {
    component = std::make_unique<PhComponent3d>();
    component->ensureScriptHost().setScriptMode(PhScriptSourceMode::Embedded);
    component->ensureScriptHost().setScriptLanguage("fake");
    component->ensureScriptHost().setScriptCode(
        std::string("class Holder : Component3d\n") + members);
    ASSERT_TRUE(component->reloadScript())
        << component->ensureScriptHost().scriptDiagnostic();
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

  EXPECT_FLOAT_EQ(box->getSize().x(), 2.0f);
  EXPECT_EQ(resourceChanges, 0);
  EXPECT_EQ(revisionChanges, 0);

  model.endEdit();
  EXPECT_EQ(resourceChanges, 1);
  EXPECT_EQ(revisionChanges, 1);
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
  PhTypeInfo *type = PhTypeRegistry::getTypeByName("Holder");
  ASSERT_NE(type, nullptr);

  EXPECT_EQ(phElementKindByName(
                type->getProperty("marks")->getMetadata("elementType")),
            "float");
  EXPECT_EQ(phElementKindByName(
                type->getProperty("labels")->getMetadata("elementType")),
            "string");
  // And a type nothing can draw says so, rather than guessing.
  EXPECT_TRUE(phElementKindByName(PhVariant(std::string("Engine"))).isEmpty());
}

} // namespace
