#include "script/PhTextEditorModel.hpp"

#include "PhEditor.hpp"
#include <PhEngine.hpp>
#include <core/PhObjectRegistry.hpp>
#include <scene/3d/PhComponent3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/PhSceneServer.hpp>
#include <scripting/PhScriptHost.hpp>
#include <scripting/PhScriptSource.hpp>
#include <scripting/PhScriptType.hpp>
#include <scripting/PhScriptingServer.hpp>
#include "PhFakeScriptLanguage.hpp"

#include <memory>
#include <string>

#include <gtest/gtest.h>

namespace {
// Editor code reaches the engine through the editor, which a test without the
// window never initializes.
const bool g_engineAttached =
    (PhEditor::attachEngine(&PhEngine::getInstance()), true);
} // namespace

// A script written on an object rather than in an asset, in the text editor.
//
// The editor's other document is a resource, which owns its own text; this one
// has no file and no resource, so the model carries the text between the object
// and the editor. Nothing else in the editor tests that crossing, and it is the
// part a person notices immediately when it is wrong: the tab opens empty, or
// saving does nothing.
namespace {

class PhTextEditorModelTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::getInstance().initialize());
  }
  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }

  void SetUp() override {
    server = PhEngine::getInstance().findSubsystem<PhScriptingServer>();
    scenes = PhEngine::getInstance().findSubsystem<PhSceneServer>();
    ASSERT_NE(server, nullptr);
    ASSERT_NE(scenes, nullptr);
    language = std::make_shared<FakeLanguage>();
    server->registerLanguage(language);

    // A scene with a runtime, because that is what the editor reads an object
    // through -- the model resolves by id on the thread that owns it.
    scene = std::make_shared<PhScene3d>();
    ASSERT_TRUE(scenes->registerScene("text-editor-test", scene));
    sceneId = QString::fromStdString(scenes->getSceneId("text-editor-test"));
    ASSERT_FALSE(sceneId.isEmpty());

    auto *node = scene->createNode("Scripted");
    ASSERT_NE(node, nullptr);
    component =
        dynamic_cast<PhComponent3d *>(node->createComponent("Component3d"));
    ASSERT_NE(component, nullptr);

    PhScriptHost &host = component->ensureScriptHost();
    host.setScriptMode(PhScriptSourceMode::Embedded);
    host.setScriptLanguage("fake");
    host.setScriptCode(kCode);
    ASSERT_TRUE(component->reloadScript()) << host.scriptDiagnostic();
    objectId = QString::fromStdString(component->getId());
  }

  void TearDown() override {
    PhScriptType::undefine("Spinner");
    PhScriptType::undefine("Twirler");
    if (scenes)
      scenes->unregisterScene("text-editor-test");
    scene.reset();
    if (server)
      server->unregisterLanguage(language->getName());
    language.reset();
  }

  static constexpr const char *kCode = "class Spinner : Component3d\n"
                                       "prop speed 90\n";

  std::shared_ptr<FakeLanguage> language;
  PhScriptingServer *server = nullptr;
  PhSceneServer *scenes = nullptr;
  std::shared_ptr<PhScene3d> scene;
  PhComponent3d *component = nullptr;
  QString sceneId;
  QString objectId;
};

TEST_F(PhTextEditorModelTest, OpensTheCodeWrittenOnTheObject) {
  PhTextEditorModel model;
  ASSERT_TRUE(model.openObjectScript(sceneId, objectId));

  EXPECT_TRUE(model.isObjectScript());
  EXPECT_EQ(model.text(), QString::fromUtf8(kCode));
  EXPECT_EQ(model.language(), QStringLiteral("fake"));
  // Said outright: an embedded script has no file, and a title that named one
  // would be a document the author could go looking for.
  EXPECT_TRUE(model.title().contains(QStringLiteral("embedded")));
  // Running means running a file, which a class in an object is not.
  EXPECT_FALSE(model.runnable());
  EXPECT_FALSE(model.dirty());
}

TEST_F(PhTextEditorModelTest, SavingWritesTheObjectAndRebuildsItsClass) {
  PhTextEditorModel model;
  ASSERT_TRUE(model.openObjectScript(sceneId, objectId));

  model.setText(QStringLiteral("class Twirler : Component3d\nprop speed 5\n"));
  EXPECT_TRUE(model.dirty()) << "an edit that is not dirty cannot be saved";
  // Not yet: the object keeps what it was running until the author says so.
  EXPECT_EQ(component->getTypeName(), "Spinner");

  ASSERT_TRUE(model.save());
  EXPECT_FALSE(model.dirty());

  // The code went back to the object, and the class was rebuilt from it.
  EXPECT_NE(component->ensureScriptHost().scriptCode().find("Twirler"),
            std::string::npos);
  EXPECT_EQ(component->getTypeName(), "Twirler");
}

// An object that runs nothing has no document, and the editor says so rather
// than opening an empty tab on it.
TEST_F(PhTextEditorModelTest, AnObjectWithNoScriptIsNotADocument) {
  auto *node = scene->createNode("Plain");
  ASSERT_NE(node, nullptr);
  auto *plain =
      dynamic_cast<PhComponent3d *>(node->createComponent("Component3d"));
  ASSERT_NE(plain, nullptr);

  PhTextEditorModel model;
  EXPECT_FALSE(
      model.openObjectScript(sceneId, QString::fromStdString(plain->getId())));
  EXPECT_FALSE(model.isObjectScript());
}

} // namespace
