#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <core/PhLog.hpp>
#include <network/PhReflectionRpc.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <os/PhFileWatcher.hpp>
#include <reflection/PhModuleInfo.hpp>
#include <reflection/PhReflection.hpp>
#include <reflection/PhSignalInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/script/PhScriptResource.hpp>
#include <scene/3d/PhComponent3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/3d/PhScene3dArchive.hpp>
#include <scene/PhDropServer.hpp>
#include <scene/composite/PhLayerComponent.hpp>
#include <scripting/PhScriptClass.hpp>
#include <scripting/PhScriptDomain.hpp>
#include <scripting/PhScriptHost.hpp>
#include <scripting/PhScriptInstance.hpp>
#include <scripting/PhScriptStubGenerator.hpp>
#include <scripting/PhScriptType.hpp>
#include <scripting/PhScriptingLanguage.hpp>
#include <scripting/PhScriptingServer.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include "PhFakeScriptLanguage.hpp"
#include "PhLogCapture.hpp"
#include "PhTestScripts.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <map>
#include <memory>
#include <string>
#include <thread>

#include <gtest/gtest.h>

namespace {

const char *kSpinner = "class Spinner : Component3d\n"
                       "prop speed 90\n"
                       "method onStart\n"
                       "method onUpdate\n";

class PhScriptClassTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    if (!PhEngine::instance().initialize())
      FAIL() << "Failed to initialize PhEngine";
  }
  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    server = PhEngine::instance().findSubsystem<PhScriptingServer>();
    ASSERT_NE(server, nullptr);
    language = std::make_shared<FakeLanguage>();
    server->registerLanguage(language);
  }

  void TearDown() override {
    // By name, not by module: each test's script asset is a module of its own.
    for (const char *name : {"Spinner", "Follower"})
      PhScriptType::undefine(name);
    if (server)
      server->unregisterLanguage(language->name());
    language.reset();
  }

  // Set up a component whose script asset defines the class. Nothing is
  // pre-loaded: attaching is what compiles the module, which is the path a
  // real scene takes.
  void configureScript(PhComponent3d &component, const char *code) {
    PhScriptHost::ensure(component).setScriptAsset(
        phTestScriptRef(code, "fake"));
  }

  PhScriptModuleSource sourceOf(const char *code) {
    PhScriptModuleSource source;
    source.id = moduleId;
    source.code = code;
    return source;
  }

  const std::string moduleId = "test/spinner";
  PhScriptingServer *server = nullptr;
  std::shared_ptr<FakeLanguage> language;
};

} // namespace

TEST_F(PhScriptClassTest, LoadingAModuleRegistersItsClassesAsTypes) {
  const PhScriptModuleResult result =
      server->loadModule("fake", sourceOf(kSpinner));
  ASSERT_TRUE(result.success) << result.diagnostic;
  ASSERT_EQ(result.classes.size(), 1u);

  PhTypeInfo *type = PhTypeRegistry::findType("Spinner");
  ASSERT_NE(type, nullptr);
  EXPECT_TRUE(PhTypeRegistry::isDynamicType(type));
  EXPECT_NE(type->findProperty("speed"), nullptr);
  EXPECT_NE(type->findMethod("onUpdate"), nullptr);
  EXPECT_EQ(PhScriptType::moduleOf("Spinner"), moduleId);

  // It shows up wherever components are offered, with no code that knows about
  // scripts.
  PhTypeInfo *base = PhTypeRegistry::findType("Component3d");
  const auto derived = PhTypeRegistry::getAllDerivedTypes(base);
  EXPECT_NE(std::find(derived.begin(), derived.end(), type), derived.end());
}

// A class name is one namespace shared with the engine's own types and with
// every other script, and define() refuses a name that is taken. Asked before
// a file is written, the refusal is a dialog instead of a line in the log and
// an asset that never loads.
TEST_F(PhScriptClassTest, ANameAlreadyTakenIsRefusedBeforeItIsUsed) {
  EXPECT_TRUE(PhScriptType::nameConflict("Spinner").empty());
  EXPECT_FALSE(PhScriptType::nameConflict("").empty());

  // A C++ type holds its name against scripts, because they land in the same
  // registry.
  EXPECT_FALSE(PhScriptType::nameConflict("Vector3f").empty());
  EXPECT_FALSE(PhScriptType::nameConflict("GraphNode").empty());

  ASSERT_TRUE(server->loadModule("fake", sourceOf(kSpinner)).success);

  // Now another module cannot have it -- and define() agrees, which is the
  // point of asking.
  EXPECT_FALSE(PhScriptType::nameConflict("Spinner", "test/other").empty());
  PhScriptClass elsewhere;
  elsewhere.name = "Spinner";
  elsewhere.moduleId = "test/other";
  elsewhere.baseTypeName = "Component3d";
  EXPECT_EQ(PhScriptType::define(elsewhere), nullptr);

  // The module that declared it can: that is a reload, not a collision.
  EXPECT_TRUE(PhScriptType::nameConflict("Spinner", moduleId).empty());
}

// A script's class is named after its asset, so renaming the asset renames the
// class -- in the file, in the registry, and on the objects that were running
// it. Leaving the class behind made the rename look like it had worked until
// something asked what the object was.
TEST_F(PhScriptClassTest,
       RenamingAScriptRenamesItsClassAndKeepsObjectsRunning) {
  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  ASSERT_NE(resources, nullptr);

  const auto path =
      std::filesystem::temp_directory_path() / "phantom-rename-class.fake";
  auto script = resources->create<PhScriptResource>("rename-class");
  ASSERT_TRUE(script);
  script->setLanguage("fake");
  script->setSourcePath(PhFilePath::toUtf8(path));
  script->setText(kSpinner);
  ASSERT_TRUE(script->saveSource());

  // The file declares one class, so it is the asset's -- including when the
  // two names have already drifted apart, which is the file someone renames to
  // put right.
  EXPECT_EQ(server->classFollowingAsset(script, "Spinner"), "Spinner");
  EXPECT_EQ(server->classFollowingAsset(script, "Something Else"), "Spinner");

  PhComponent3d component;
  PhScriptHost::ensure(component).setScriptAsset(
      PhRef<PhScriptResource>(script));
  ASSERT_TRUE(component.reloadScript())
      << PhScriptHost::ensure(component).scriptDiagnostic();
  ASSERT_TRUE(PhScriptHost::ensure(component).attachScript());
  EXPECT_EQ(component.typeName(), "Spinner");
  // What the object had made of itself while running.
  PhScriptHost::ensure(component).scriptInstance()->set("speed",
                                                        PhVariant(42.0));

  // A name the engine already holds is refused, and the file is left alone --
  // a rename that half happened is worse than one that did not.
  EXPECT_FALSE(
      server->renameScriptClass(script, "Spinner", "Vector3f").empty());
  EXPECT_NE(script->text().find("class Spinner"), std::string::npos);
  EXPECT_EQ(component.typeName(), "Spinner");

  EXPECT_EQ(server->renameScriptClass(script, "Spinner", "Twirler"), "");
  EXPECT_NE(script->text().find("class Twirler"), std::string::npos);
  EXPECT_NE(PhTypeRegistry::findType("Twirler"), nullptr);
  EXPECT_EQ(PhTypeRegistry::findType("Spinner"), nullptr);

  // The object was re-pointed rather than left holding a name nothing answers
  // to, which is what an open scene full of scripts depends on.
  EXPECT_EQ(component.typeName(), "Twirler");
  EXPECT_FALSE(PhScriptHost::ensure(component).scriptMissing());
  ASSERT_NE(PhScriptHost::ensure(component).scriptInstance(), nullptr);
  // Still running, and still itself: the class was recompiled, the object was
  // not, so its state comes across the way a hot reload carries it.
  EXPECT_DOUBLE_EQ(
      PhScriptHost::ensure(component).scriptInstance()->get("speed").toDouble(),
      42.0);

  PhScriptType::undefine("Twirler");
  resources->destroy("rename-class");
  std::filesystem::remove(path);
}

// The other scripts that name this one. Left behind, they fail on the next load
// -- a Python import that resolves to nothing, a C# type that is gone -- with
// nothing to say the rename was what did it.
TEST_F(PhScriptClassTest, ARenameReachesTheScriptsThatImportIt) {
  auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  ASSERT_NE(assets, nullptr);

  const auto oldAssetsRoot = PhFilePath::assetsRoot();
  const auto root =
      std::filesystem::temp_directory_path() / "PhantomRenameImportsTest";
  const auto assetsDir = root / "assets";
  std::filesystem::remove_all(root);
  std::filesystem::create_directories(assetsDir);
  PhFilePath::setAssetsRoot(assetsDir);

  const auto makeScript = [&](const char *name, const std::string &code) {
    const auto path = assetsDir / (std::string(name) + ".asset");
    EXPECT_TRUE(assets->createAsset("ScriptResource", PhFilePath::toUtf8(path),
                                    ".fake"));
    auto resource = std::dynamic_pointer_cast<PhScriptResource>(
        assets->openAsset(PhFilePath::toUtf8(path)));
    EXPECT_TRUE(resource);
    if (resource) {
      resource->setText(code);
      EXPECT_TRUE(resource->saveSource());
    }
    return resource;
  };

  auto spinner = makeScript("Spinner", "class Spinner : Component3d\n"
                                       "prop speed 90\n");
  // Another script naming it: the class, and the module it comes from --
  // which is the asset's own name.
  auto user = makeScript("User", "import Spinner\n"
                                 "class User : Component3d\n"
                                 "objprop friend Spinner\n"
                                 "# Spinner is the fast one\n");
  ASSERT_TRUE(spinner);
  ASSERT_TRUE(user);
  ASSERT_FALSE(server->classesOfScript(spinner).empty());

  EXPECT_EQ(server->renameScriptClass(spinner, "Spinner", "Twirler", "Spinner",
                                      "Twirler"),
            "");

  PhFile written(user->sourcePath());
  ASSERT_TRUE(written.open(PhFile::ReadOnly | PhFile::Text));
  const std::string after = written.readAll();
  EXPECT_NE(after.find("import Twirler"), std::string::npos) << after;
  EXPECT_NE(after.find("objprop friend Twirler"), std::string::npos) << after;
  // Its own class is not the one being renamed.
  EXPECT_NE(after.find("class User"), std::string::npos) << after;
  // The known cost of not carrying a parser: a comment saying the word is
  // rewritten too. Said here so the trade is a decision rather than a surprise.
  EXPECT_NE(after.find("# Twirler is the fast one"), std::string::npos)
      << after;
  written.close();

  PhScriptType::undefine("Twirler");
  PhScriptType::undefine("User");
  PhFilePath::setAssetsRoot(oldAssetsRoot);
  std::filesystem::remove_all(root);
}

// The scenes nobody has open hold the class by name, and a rename has to reach
// them or the project half-works. What it must *not* do is replace the word
// wherever it appears: an object is named after its script, and a blind pass
// would rename that, every string mentioning it and every comment.
TEST_F(PhScriptClassTest,
       ARenameReachesClosedScenesWithoutRewritingEverything) {
  auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  ASSERT_NE(assets, nullptr);

  const auto oldAssetsRoot = PhFilePath::assetsRoot();
  const auto root =
      std::filesystem::temp_directory_path() / "PhantomRenameSceneTest";
  const auto assetsDir = root / "assets";
  std::filesystem::remove_all(root);
  std::filesystem::create_directories(assetsDir);
  PhFilePath::setAssetsRoot(assetsDir);

  const auto scenePath = assetsDir / "Level.asset";
  ASSERT_TRUE(assets->createAsset("Scene3d", PhFilePath::toUtf8(scenePath)));

  // A scene as the archive writes one: the class is a type, and the same word
  // is also the object's name and part of a sentence.
  const auto dataPath = assetsDir / "Level.scene";
  const std::string before = R"(name = "Spinner Platform"
label = "Spinner is the fast one"
__type = "Spinner"

[script]
className = "Spinner"
)";
  {
    PhFile file(PhFilePath::toUtf8(dataPath));
    ASSERT_TRUE(file.open(PhFile::WriteOnly | PhFile::Truncate | PhFile::Text));
    ASSERT_TRUE(file.write(before));
  }

  EXPECT_EQ(server->renameClassInProjectFiles("Spinner", "Twirler"), 1u);

  PhFile written(PhFilePath::toUtf8(dataPath));
  ASSERT_TRUE(written.open(PhFile::ReadOnly | PhFile::Text));
  const std::string after = written.readAll();
  EXPECT_NE(after.find("__type = \"Twirler\""), std::string::npos) << after;
  EXPECT_NE(after.find("className = \"Twirler\""), std::string::npos) << after;
  // Untouched: a name is a name, and a sentence is a sentence.
  EXPECT_NE(after.find("name = \"Spinner Platform\""), std::string::npos)
      << after;
  EXPECT_NE(after.find("label = \"Spinner is the fast one\""),
            std::string::npos)
      << after;
  written.close();

  PhFilePath::setAssetsRoot(oldAssetsRoot);
  std::filesystem::remove_all(root);
}

// The asset browser's own sequence: find the class named after the asset, move
// the files, then rename the class. Written down because the editor cannot be
// clicked from here and every step of it depends on the one before.
TEST_F(PhScriptClassTest, TheAssetBrowsersRenameSequenceRenamesTheClass) {
  auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  ASSERT_NE(assets, nullptr);

  const auto oldAssetsRoot = PhFilePath::assetsRoot();
  const auto root =
      std::filesystem::temp_directory_path() / "PhantomBrowserRenameTest";
  const auto assetsDir = root / "assets";
  std::filesystem::remove_all(root);
  std::filesystem::create_directories(assetsDir);
  PhFilePath::setAssetsRoot(assetsDir);

  const auto assetPath = assetsDir / "Spinner.asset";
  ASSERT_TRUE(assets->createAsset("ScriptResource",
                                  PhFilePath::toUtf8(assetPath), ".fake"));
  auto script = std::dynamic_pointer_cast<PhScriptResource>(
      assets->openAsset(PhFilePath::toUtf8(assetPath)));
  ASSERT_TRUE(script);
  script->setText(kSpinner);
  ASSERT_TRUE(script->saveSource());

  // What the browser asks before it touches anything. The asset is called
  // Spinner here; a file whose class drifted from its asset name is the case
  // that used to opt itself out for good.
  const std::string oldClass = server->classFollowingAsset(script, "Spinner");
  ASSERT_EQ(oldClass, "Spinner");

  ASSERT_TRUE(assets->renameAsset(PhFilePath::toUtf8(assetPath), "Twirler"));
  EXPECT_EQ(server->renameScriptClass(script, oldClass, "Twirler"), "");

  // The file the rename moved is the one that now declares the new class.
  const auto renamedPath = assetsDir / "Twirler.fake";
  ASSERT_TRUE(PhFile::exists(PhFilePath::toUtf8(renamedPath)));
  PhFile written(PhFilePath::toUtf8(renamedPath));
  ASSERT_TRUE(written.open(PhFile::ReadOnly | PhFile::Text));
  EXPECT_NE(written.readAll().find("class Twirler"), std::string::npos);
  EXPECT_NE(PhTypeRegistry::findType("Twirler"), nullptr);
  written.close();

  PhScriptType::undefine("Twirler");
  PhFilePath::setAssetsRoot(oldAssetsRoot);
  std::filesystem::remove_all(root);
}

// What came of a *re*compile, in the log.
//
// Loading is not news: every start-up loads every script, and the asset browser
// loads one again whenever a folder is expanded. What the author wants to hear
// is that the file they just edited was built again, and how it went.
TEST_F(PhScriptClassTest, OnlyARecompileIsWorthALine) {
  auto sink = installSink();
  // Its own module: what has already been said is remembered per module, and
  // another test in this binary has compiled the fixture's one.
  const auto sourceOfOwn = [](const std::string &code) {
    PhScriptModuleSource source;
    source.id = "test/compile-report";
    source.code = code;
    return source;
  };

  ASSERT_TRUE(server->loadModule("fake", sourceOfOwn(kSpinner)).success);
  EXPECT_FALSE(sink->mentions({"Recompiled"}))
      << "loading a script for the first time is not news";

  sink->lines.clear();
  ASSERT_TRUE(server->loadModule("fake", sourceOfOwn(kSpinner)).success);
  EXPECT_FALSE(sink->mentions({"Recompiled"})) << "nothing was rebuilt";

  // The author edited it.
  sink->lines.clear();
  ASSERT_TRUE(server
                  ->loadModule("fake", sourceOfOwn(std::string(kSpinner) +
                                                   "prop turn 1\n"))
                  .success);
  EXPECT_TRUE(sink->mentions({"Recompiled", "Spinner"}));

  // A failure is news whenever it happens.
  sink->lines.clear();
  EXPECT_FALSE(server->loadModule("fake", sourceOfOwn("error\n")).success);
  EXPECT_TRUE(sink->mentions({"does not compile", "deliberate failure"}));

  // And so is the way back -- however it came about. A script can be put right
  // by an edit to another file, so this does not wait for its own text to
  // change.
  sink->lines.clear();
  ASSERT_TRUE(server->loadModule("fake", sourceOfOwn("error\n")).success ==
              false);
  ASSERT_TRUE(server->loadModule("fake", sourceOfOwn(kSpinner)).success);
  EXPECT_TRUE(sink->mentions({"Recompiled", "Spinner"}));

  server->unloadModule("fake", "test/compile-report");
}

// Whole words: `Spinner` inside `SpinnerBase` is a different name.
TEST_F(PhScriptClassTest, ARenameTouchesTheNameAndNotWordsContainingIt) {
  const std::string code = "class Spinner : Component3d\n"
                           "prop SpinnerSpeed 1\n"
                           "objprop mine Spinner\n";
  EXPECT_EQ(language->renameClass(code, "Spinner", "Twirler"),
            "class Twirler : Component3d\n"
            "prop SpinnerSpeed 1\n"
            "objprop mine Twirler\n");
}

// The declaration itself, in the two languages that ship. Nothing about it is
// special to the default rename -- which is the point: the line a person would
// otherwise fix by hand is a whole-word occurrence like any other.
TEST_F(PhScriptClassTest, ARenameRewritesTheDeclarationItself) {
  EXPECT_EQ(language->renameClass("public class NewScript : PhGraphNode\n"
                                  "{\n"
                                  "    [Input] public double Value = 0.0;\n"
                                  "}\n",
                                  "NewScript", "Adder"),
            "public class Adder : PhGraphNode\n"
            "{\n"
            "    [Input] public double Value = 0.0;\n"
            "}\n");

  EXPECT_EQ(language->renameClass("class NewScript(PhGraphNode):\n"
                                  "    value: float = input_port(0.0)\n",
                                  "NewScript", "Adder"),
            "class Adder(PhGraphNode):\n"
            "    value: float = input_port(0.0)\n");

  // And the base class keeps its name, whatever the class is called.
  EXPECT_EQ(language->renameClass("class PhGraphNodeUser(PhGraphNode):\n",
                                  "PhGraphNodeUser", "Adder"),
            "class Adder(PhGraphNode):\n");
}

TEST_F(PhScriptClassTest, ScriptsMayOnlyExtendHostedBases) {
  PhScriptClass cls;
  cls.name = "Rogue";
  cls.moduleId = moduleId;
  cls.baseTypeName = "Resource"; // no host drives a scripted resource
  EXPECT_EQ(PhScriptType::define(cls), nullptr);
  EXPECT_EQ(PhTypeRegistry::findType("Rogue"), nullptr);
}

TEST_F(PhScriptClassTest, ComponentReportsTheScriptTypeAndItsProperties) {
  PhComponent3d component;
  configureScript(component, kSpinner);
  ASSERT_TRUE(component.reloadScript())
      << PhScriptHost::ensure(component).scriptDiagnostic();

  EXPECT_EQ(component.typeName(), "Spinner");
  EXPECT_TRUE(component.isInstanceOf("Spinner"));
  EXPECT_TRUE(component.isInstanceOf("Component3d"));

  // The exported member is reachable through the generic object API, which is
  // what the property panel, the AI tools and undo all use.
  EXPECT_DOUBLE_EQ(component.getProperty("speed").toDouble(), 90.0);
  EXPECT_TRUE(component.setProperty("speed", 45.0));
  EXPECT_DOUBLE_EQ(component.getProperty("speed").toDouble(), 45.0);
}

// A member typed as one of the engine's own objects is a reference to one, and
// a reference is an id: a pointer survives neither the scene file nor the
// target being rebuilt on the next load. What the script is handed is still the
// object -- the id is how it is stored, not how it is used.
TEST_F(PhScriptClassTest, AnObjectMemberIsAReferenceStoredAsAnId) {
  PhScene3d scene;
  auto *target = scene.createNode("Target");
  auto *other = scene.createNode("Other");
  auto *node = scene.createNode("Follower Node");
  ASSERT_NE(target, nullptr);
  ASSERT_NE(other, nullptr);
  ASSERT_NE(node, nullptr);

  auto *component =
      dynamic_cast<PhComponent3d *>(node->createComponent("Component3d"));
  ASSERT_NE(component, nullptr);
  configureScript(*component, "class Follower : Component3d\n"
                              "objprop target Node3d\n");
  ASSERT_TRUE(component->reloadScript())
      << PhScriptHost::ensure(*component).scriptDiagnostic();

  PhTypeInfo *type = PhTypeRegistry::findType("Follower");
  ASSERT_NE(type, nullptr);
  const PhPropertyInfo *property = type->findProperty("target");
  ASSERT_NE(property, nullptr);
  // Declared as a native reference is. The value alone is an id.
  EXPECT_EQ(property->type(), PhTypeRegistry::getType<PhNode3d>());
  EXPECT_EQ(property->refType(), property->type());

  ASSERT_TRUE(component->setProperty("target", target->id()));
  EXPECT_EQ(component->getProperty("target").toString(), target->id());

  // Resolved when the object is built, not when the value was set: on load the
  // target may not exist yet.
  component->startNode();
  auto *instance = static_cast<FakeInstance *>(
      PhScriptHost::ensure(*component).scriptInstance());
  ASSERT_NE(instance, nullptr);
  const PhVariant &handed = instance->members["target"];
  ASSERT_TRUE(handed.isRawRef()) << "the script was handed the id itself";
  EXPECT_EQ(handed.rawPtr(), static_cast<PhObject *>(target));

  // ...and again when it changes under a running script.
  ASSERT_TRUE(component->setProperty("target", other->id()));
  EXPECT_EQ(instance->members["target"].rawPtr(),
            static_cast<PhObject *>(other));
  // The panel and the scene file still see the id.
  EXPECT_EQ(component->getProperty("target").toString(), other->id());

  component->stopNode();
}

// The object itself is as good as its id: MCP and another script hand over one.
// Kept as the id all the same -- a pointer left in a list outlives its object
// -- and an object the member does not take is refused.
TEST_F(PhScriptClassTest, AReferenceTakesTheObjectAndKeepsItsId) {
  PhScene3d scene;
  auto *target = scene.createNode("Target");
  auto *node = scene.createNode("Follower Node");
  auto *component =
      dynamic_cast<PhComponent3d *>(node->createComponent("Component3d"));
  ASSERT_NE(component, nullptr);
  configureScript(*component, "class Follower : Component3d\n"
                              "objprop target Node3d\n"
                              "listprop targets Node3d\n");
  ASSERT_TRUE(component->reloadScript())
      << PhScriptHost::ensure(*component).scriptDiagnostic();

  const auto listOf = [](PhObject *object) {
    auto list = std::make_shared<std::vector<PhVariant>>();
    list->push_back(PhVariant::fromRawPtr(object, &typeid(PhObject)));
    return PhVariant(list);
  };
  ASSERT_TRUE(component->setProperty(
      "target", PhVariant::fromRawPtr(static_cast<PhObject *>(target),
                                      &typeid(PhObject))));
  EXPECT_EQ(component->getProperty("target").toString(), target->id());
  ASSERT_TRUE(component->setProperty("targets", listOf(target)));
  const auto kept =
      component->getProperty("targets").getAs<std::vector<PhVariant>>();
  ASSERT_NE(kept, nullptr);
  ASSERT_EQ(kept->size(), 1u);
  ASSERT_TRUE(kept->at(0).isString());
  EXPECT_EQ(kept->at(0).toString(), target->id());

  EXPECT_ANY_THROW(component->setProperty(
      "target", PhVariant::fromRawPtr(static_cast<PhObject *>(component),
                                      &typeid(PhObject))));
  EXPECT_ANY_THROW(component->setProperty("targets", listOf(component)));
  EXPECT_EQ(component->getProperty("target").toString(), target->id());

  // Cleared the way a native one is.
  EXPECT_TRUE(component->setProperty("target", PhVariant()));
  EXPECT_EQ(component->getProperty("target").toString(), "");
}

// A class may name one the same file declares further down, or one a file not
// read yet does. The member is there once that class is.
TEST_F(PhScriptClassTest, AClassMayNameOneRegisteredAfterIt) {
  const char *code = "class Follower : Component3d\n"
                     "objprop leader Spinner\n"
                     "listprop pack Spinner\n"
                     "method chase who:Spinner -> Spinner\n"
                     "signal caught Spinner\n"
                     "class Spinner : Component3d\n"
                     "prop speed 1\n";
  const auto expectNamed = [](PhTypeInfo *spinner) {
    PhTypeInfo *follower = PhTypeRegistry::findType("Follower");
    ASSERT_NE(follower, nullptr);
    ASSERT_NE(follower->findProperty("leader"), nullptr);
    EXPECT_EQ(follower->findProperty("leader")->refType(), spinner);
    ASSERT_NE(follower->findProperty("pack"), nullptr);
    EXPECT_EQ(follower->findProperty("pack")->elementRefType(), spinner);
    const PhMethodInfo *chase = follower->findMethod("chase");
    ASSERT_NE(chase, nullptr);
    ASSERT_EQ(chase->parameters().size(), 1u);
    EXPECT_EQ(chase->parameters()[0].type(), spinner);
    EXPECT_EQ(chase->returnType(), spinner);
    ASSERT_NE(follower->findSignal("caught"), nullptr);
    EXPECT_EQ(follower->findSignal("caught")->eventType(), spinner);
  };
  ASSERT_TRUE(server->loadModule("fake", sourceOf(code)).success);
  PhTypeInfo *spinner = PhTypeRegistry::findType("Spinner");
  ASSERT_NE(spinner, nullptr);
  expectNamed(spinner);

  // Read again with the class known: nothing has changed.
  ASSERT_TRUE(server->loadModule("fake", sourceOf(code)).success);
  expectNamed(PhTypeRegistry::findType("Spinner"));

  // The same across two files, the naming one first.
  PhScriptType::undefine("Follower");
  PhScriptType::undefine("Spinner");
  PhScriptModuleSource first = sourceOf("class Follower : Component3d\n"
                                        "objprop leader Spinner\n");
  first.id = "test/first";
  ASSERT_TRUE(server->loadModule("fake", first).success);
  EXPECT_EQ(PhTypeRegistry::findType("Follower")->findProperty("leader"),
            nullptr);
  ASSERT_TRUE(server->loadModule("fake", sourceOf(kSpinner)).success);
  const PhPropertyInfo *leader =
      PhTypeRegistry::findType("Follower")->findProperty("leader");
  ASSERT_NE(leader, nullptr);
  EXPECT_EQ(leader->refType(), PhTypeRegistry::findType("Spinner"));
}

// A script given another scripted object is given the script that runs there,
// whichever of the two starts first and however often it is built anew.
TEST_F(PhScriptClassTest, AReferenceIsHandedAgainWhenItsTargetStarts) {
  const char *code = "class Follower : Component3d\n"
                     "objprop leader Spinner\n"
                     "class Spinner : Component3d\n"
                     "prop speed 1\n";
  PhScene3d scene;
  auto *follower = dynamic_cast<PhComponent3d *>(
      scene.createNode("Follower Node")->createComponent("Component3d"));
  auto *leader = dynamic_cast<PhComponent3d *>(
      scene.createNode("Leader Node")->createComponent("Component3d"));
  ASSERT_NE(follower, nullptr);
  ASSERT_NE(leader, nullptr);
  PhScriptHost &follows = PhScriptHost::ensure(*follower);
  PhScriptHost &leads = PhScriptHost::ensure(*leader);
  const auto script = phTestScriptRef(code, "fake");
  follows.setScriptAsset(script);
  follows.setScriptClass("Follower");
  leads.setScriptAsset(script);
  leads.setScriptClass("Spinner");
  ASSERT_TRUE(follower->reloadScript()) << follows.scriptDiagnostic();
  ASSERT_TRUE(leader->reloadScript()) << leads.scriptDiagnostic();
  // By the object, as the panel and MCP set one: found by its id and held as
  // the class the script extends.
  PhTypeInfo *spinner = PhTypeRegistry::findType("Spinner");
  std::string error;
  ASSERT_TRUE(follower->setProperty(
      "leader", PhAssetServer::resolveReference(leader->id(), spinner, &error)))
      << error;
  EXPECT_EQ(follower->getProperty("leader").toString(), leader->id());
  EXPECT_FALSE(PhAssetServer::resolveReference(follower->id(), spinner, &error)
                   .isValid());

  follower->startNode();
  auto *instance = static_cast<FakeInstance *>(follows.scriptInstance());
  ASSERT_NE(instance, nullptr);
  EXPECT_EQ(PhScriptHost::instanceFor(*follower, instance->members["leader"]),
            nullptr);

  instance->members.erase("leader");
  leader->startNode();
  ASSERT_TRUE(instance->members.contains("leader")) << "not told it started";
  EXPECT_EQ(PhScriptHost::instanceFor(*follower, instance->members["leader"]),
            leads.scriptInstance());

  instance->members.erase("leader");
  ASSERT_TRUE(leads.reattachScript()) << leads.scriptDiagnostic();
  EXPECT_TRUE(instance->members.contains("leader"))
      << "not told it was rebuilt";

  // What no longer names it is left alone.
  ASSERT_TRUE(follower->setProperty("leader", PhVariant()));
  instance->members.erase("leader");
  ASSERT_TRUE(leads.reattachScript()) << leads.scriptDiagnostic();
  EXPECT_FALSE(instance->members.contains("leader"));

  follower->stopNode();
  leader->stopNode();
}

// What a script tells is heard the way the engine's own signals are, by
// whoever connected -- before the script ran, and after it was built anew.
TEST_F(PhScriptClassTest, ASignalAScriptDeclaresIsHeard) {
  PhComponent3d component;
  configureScript(component, "class Spinner : Component3d\n"
                             "signal turned double\n"
                             "signal stopped\n"
                             "signal caught Node3d\n");
  PhScriptHost &host = PhScriptHost::ensure(component);
  ASSERT_TRUE(component.reloadScript()) << host.scriptDiagnostic();

  PhTypeInfo *type = component.typeInfo();
  const PhSignalInfo *turned = type->findSignal("turned");
  ASSERT_NE(turned, nullptr);
  EXPECT_EQ(turned->eventType(), PhTypeRegistry::getType<double>());
  ASSERT_NE(type->findSignal("stopped"), nullptr);
  ASSERT_NE(type->findSignal("stopped")->eventTypeId(), nullptr);
  EXPECT_EQ(*type->findSignal("stopped")->eventTypeId(), typeid(void));

  // The declaration goes with a reload; a connection is ended by a copy of it.
  const PhSignalInfo kept = *turned;
  std::vector<double> heard;
  const uint64_t connection = kept.connect(&component, [&](const void *event) {
    heard.push_back(kept.copyEvent(event).toDouble());
  });
  ASSERT_TRUE(host.attachScript()) << host.scriptDiagnostic();
  EXPECT_TRUE(host.tell("turned", PhVariant(1.5)));
  // As wide as its language makes a number.
  EXPECT_TRUE(host.tell("turned", PhVariant(int64_t(2))));
  ASSERT_TRUE(host.reattachScript()) << host.scriptDiagnostic();
  EXPECT_TRUE(host.tell("turned", PhVariant(3.0)));
  EXPECT_EQ(heard, (std::vector<double>{1.5, 2.0, 3.0}));

  const auto log = installSink();
  EXPECT_FALSE(host.tell("turned", PhVariant(std::string("fast"))));
  EXPECT_TRUE(log->mentions({"Spinner.turned"}));
  EXPECT_TRUE(host.tell("stopped", PhVariant()));
  EXPECT_FALSE(host.tell("stopped", PhVariant(1.0)));
  EXPECT_FALSE(host.tell("nope", PhVariant()));
  EXPECT_TRUE(log->mentions({"no signal 'nope'"}));

  // An object of the kind it carries, nothing, and not one of another kind.
  PhNode3d node;
  EXPECT_TRUE(
      host.tell("caught", PhVariant::fromRawPtr(static_cast<PhObject *>(&node),
                                                &typeid(PhObject))));
  EXPECT_TRUE(host.tell("caught", PhVariant()));
  EXPECT_FALSE(host.tell(
      "caught", PhVariant::fromRawPtr(static_cast<PhObject *>(&component),
                                      &typeid(PhObject))));

  kept.disconnect(&component, connection);
  EXPECT_TRUE(host.tell("turned", PhVariant(4.0)));
  EXPECT_EQ(heard.size(), 3u);
}

// The same list to everyone who heard it, and none of it the script's own.
TEST_F(PhScriptClassTest, WhatASignalTellsIsACopy) {
  PhComponent3d component;
  configureScript(component, "class Spinner : Component3d\n"
                             "signal seen any\n");
  PhScriptHost &host = PhScriptHost::ensure(component);
  ASSERT_TRUE(component.reloadScript()) << host.scriptDiagnostic();
  PhVariant heard;
  host.connect("seen", [&](const PhVariant &event) { heard = event; });

  auto list = std::make_shared<std::vector<PhVariant>>();
  list->push_back(PhVariant(1.0));
  ASSERT_TRUE(host.tell("seen", PhVariant(list)));
  list->push_back(PhVariant(2.0));
  const auto kept = heard.getAs<std::vector<PhVariant>>();
  ASSERT_NE(kept, nullptr);
  EXPECT_EQ(kept->size(), 1u);
}

// An MCP client finds a script's signal and hears it as it does the engine's.
TEST_F(PhScriptClassTest, AScriptsSignalIsWatched) {
  PhComponent3d component;
  configureScript(component, "class Spinner : Component3d\n"
                             "signal turned double\n");
  PhScriptHost &host = PhScriptHost::ensure(component);
  ASSERT_TRUE(component.reloadScript()) << host.scriptDiagnostic();

  const PhArchive target = PhArchive::object({{"object", component.id()}});
  const std::string described =
      PhReflectionRpc::describeObject(target).toJson();
  EXPECT_NE(described.find("turned"), std::string::npos) << described;

  PhArchive params = target;
  params["signal"] = "turned";
  const PhArchive watch = PhReflectionRpc::watchSignal(params);
  EXPECT_EQ(watch["eventType"], "double") << watch.toJson();
  host.tell("turned", PhVariant(4.5));
  const PhArchive asked = PhArchive::object({{"watch", watch["watch"]}});
  const PhArchive heard = PhReflectionRpc::watchedEvents(asked);
  ASSERT_EQ(heard["events"].size(), 1u) << heard.toJson();
  EXPECT_DOUBLE_EQ(heard["events"][0].asDouble(), 4.5);
  PhReflectionRpc::unwatchSignal(asked);
}

// What it points at may be in a scene that is not open. Saving and loading
// without it must not lose which one it was.
TEST_F(PhScriptClassTest, AReferenceToWhatIsNotThereKeepsItsId) {
  const char *code = "class Follower : Component3d\n"
                     "objprop target Node3d\n";
  PhComponent3d component;
  configureScript(component, code);
  ASSERT_TRUE(component.reloadScript());
  ASSERT_TRUE(component.setProperty("target", std::string("ELSEWHERE")));

  const PhArchive saved =
      PhReflectionArchive::save(&component, component.typeInfo());
  ASSERT_NE(saved.find("target"), nullptr);
  EXPECT_EQ(saved.find("target")->asString(), "ELSEWHERE");

  PhComponent3d restored;
  configureScript(restored, code);
  ASSERT_TRUE(restored.reloadScript());
  PhReflectionArchive::load(&restored, restored.typeInfo(), saved);
  EXPECT_EQ(restored.getProperty("target").toString(), "ELSEWHERE");
}

// The panel edits a container in place and keeps the one before as what an undo
// puts back: both have to be copies of what the host keeps.
TEST_F(PhScriptClassTest, AListReadIsNotTheListKept) {
  PhComponent3d component;
  configureScript(component, "class Follower : Component3d\n"
                             "listprop marks double\n");
  ASSERT_TRUE(component.reloadScript());
  auto marks = std::make_shared<std::vector<PhVariant>>();
  marks->push_back(PhVariant(1.5));
  ASSERT_TRUE(component.setProperty("marks", PhVariant(marks)));

  const auto read =
      component.getProperty("marks").getAs<std::vector<PhVariant>>();
  ASSERT_NE(read, nullptr);
  read->push_back(PhVariant(2.5));
  EXPECT_EQ(
      component.getProperty("marks").getAs<std::vector<PhVariant>>()->size(),
      1u);
}

TEST_F(PhScriptClassTest, AMethodSaysWhatItTakesAndReturns) {
  ASSERT_TRUE(
      server
          ->loadModule("fake", sourceOf("class Follower : Component3d\n"
                                        "method advance distance:double "
                                        "target:Node3d with:any "
                                        "speed:double=2 -> bool\n"
                                        "method stop -> void\n"
                                        "method open\n"))
          .success);
  PhTypeInfo *type = PhTypeRegistry::findType("Follower");
  ASSERT_NE(type, nullptr);

  const PhMethodInfo *advance = type->findMethod("advance");
  ASSERT_NE(advance, nullptr);
  const std::vector<PhParameterInfo> &parameters = advance->parameters();
  ASSERT_EQ(parameters.size(), 4u);
  EXPECT_EQ(parameters[0].name(), "distance");
  EXPECT_EQ(parameters[0].type(), PhTypeRegistry::getType<double>());
  EXPECT_FALSE(parameters[0].hasDefaultValue());
  EXPECT_EQ(parameters[1].type(), PhTypeRegistry::getType<PhNode3d>());
  EXPECT_EQ(parameters[2].type(), nullptr) << "it did not say";
  ASSERT_TRUE(parameters[3].hasDefaultValue());
  EXPECT_DOUBLE_EQ(parameters[3].defaultValue().toDouble(), 2.0);
  EXPECT_EQ(advance->returnType(), PhTypeRegistry::getType<bool>());

  // Nothing returned is not the same as not having said.
  ASSERT_NE(type->findMethod("stop")->returnTypeId(), nullptr);
  EXPECT_EQ(*type->findMethod("stop")->returnTypeId(), typeid(void));
  EXPECT_EQ(type->findMethod("open")->returnTypeId(), nullptr);
}

// What scripts declare is found where native types are, and kept out of the API
// generated for them: that one may not depend on which scripts were loaded.
TEST_F(PhScriptClassTest, WhatAScriptDeclaresIsInTheScriptModule) {
  ASSERT_TRUE(
      server->loadModule("fake", sourceOf("class Follower : Component3d\n"))
          .success);
  PhTypeInfo *type = PhTypeRegistry::findType("Follower");
  ASSERT_NE(type, nullptr);
  ASSERT_NE(type->module(), nullptr);
  EXPECT_EQ(type->module()->name(), PhScriptType::kModule);

  PhScriptEnum mood{"FollowerMood", moduleId, {{"Calm", 0}, {"Wild", 1}}};
  PhEnumInfo *declared = PhScriptType::defineEnum(mood);
  ASSERT_NE(declared, nullptr);
  const auto enums = PhTypeRegistry::allEnums();
  EXPECT_NE(std::ranges::find(enums, declared), enums.end());

  for (const std::string &generated :
       {PhScriptStubGenerator::generatePython(),
        PhScriptStubGenerator::generatePythonModule(
            std::string(PhScriptType::kModule)),
        PhScriptStubGenerator::generateCSharpModule(
            std::string(PhScriptType::kModule))}) {
    EXPECT_EQ(generated.find("Follower"), std::string::npos);
    EXPECT_EQ(generated.find("FollowerMood"), std::string::npos);
  }
  PhScriptType::undefineEnum("FollowerMood");
}

// A resource member is a reference as well, but not the same kind. A resource
// is held by a shared pointer that outlives the scene graph, so there is
// nothing to look up again after a load -- and the engine already has a form
// for that one, which is also what puts assets in the picker instead of scene
// objects.
TEST_F(PhScriptClassTest, AResourceMemberIsHeldRatherThanLookedUp) {
  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  ASSERT_NE(resources, nullptr);
  auto script = resources->create<PhScriptResource>("held-script");
  ASSERT_TRUE(script);

  PhComponent3d component;
  configureScript(component, "class Follower : Component3d\n"
                             "objprop clip ScriptResource\n");
  ASSERT_TRUE(component.reloadScript())
      << PhScriptHost::ensure(component).scriptDiagnostic();

  PhTypeInfo *type = PhTypeRegistry::findType("Follower");
  ASSERT_NE(type, nullptr);
  const PhPropertyInfo *property = type->findProperty("clip");
  ASSERT_NE(property, nullptr);

  // The resource's own type, a reference the way a native one is. That is what
  // serializes as an id and offers assets in the picker.
  EXPECT_EQ(property->type(), PhTypeRegistry::findType("ScriptResource"));
  EXPECT_EQ(property->refType(), property->type());

  ASSERT_TRUE(component.setProperty("clip", PhVariant(script)));
  EXPECT_EQ(component.getProperty("clip").objectRef().get(), script.get());

  // ...and it is the resource the script is handed, not an id.
  component.startNode();
  auto *instance = static_cast<FakeInstance *>(
      PhScriptHost::ensure(component).scriptInstance());
  ASSERT_NE(instance, nullptr);
  EXPECT_EQ(instance->members["clip"].objectRef().get(), script.get());
  component.stopNode();

  resources->destroy("held-script");
}

// A list survives a save and a load. The engine has one list type for every
// element type -- there is no vector<T> to instantiate from a name learned at
// runtime -- so what it holds is metadata, and the elements carry their own
// types through the archive.
TEST_F(PhScriptClassTest, AListPropertyIsSavedAndRestored) {
  PhComponent3d component;
  configureScript(component, "class Follower : Component3d\n"
                             "listprop marks double\n");
  ASSERT_TRUE(component.reloadScript())
      << PhScriptHost::ensure(component).scriptDiagnostic();

  // Nothing authored yet, and still a list rather than nothing: the panel and
  // the archive both fill a container in place, so one has to be there.
  PhVariant empty = component.getProperty("marks");
  ASSERT_NE(empty.getAs<std::vector<PhVariant>>(), nullptr);

  auto marks = std::make_shared<std::vector<PhVariant>>();
  marks->push_back(PhVariant(1.5));
  marks->push_back(PhVariant(2.5));
  ASSERT_TRUE(component.setProperty("marks", PhVariant(marks)));

  const PhArchive saved =
      PhReflectionArchive::save(&component, component.typeInfo());
  const PhArchive *written = saved.find("marks");
  ASSERT_NE(written, nullptr) << "the list was not written";
  ASSERT_TRUE(written->isArray());
  ASSERT_EQ(written->size(), 2u);

  PhComponent3d restored;
  configureScript(restored, "class Follower : Component3d\n"
                            "listprop marks double\n");
  ASSERT_TRUE(restored.reloadScript());
  PhReflectionArchive::load(&restored, restored.typeInfo(), saved);

  auto read = restored.getProperty("marks").getAs<std::vector<PhVariant>>();
  ASSERT_NE(read, nullptr);
  ASSERT_EQ(read->size(), 2u);
  EXPECT_DOUBLE_EQ(read->at(1).toDouble(), 2.5);
}

// A list of object references. Same bargain as a single one -- ids are what a
// scene file can hold and what survives the targets being rebuilt -- and the
// script is still handed the objects.
TEST_F(PhScriptClassTest, AListOfObjectReferencesIsStoredAsIds) {
  PhScene3d scene;
  auto *first = scene.createNode("First");
  auto *second = scene.createNode("Second");
  auto *node = scene.createNode("Follower Node");
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  ASSERT_NE(node, nullptr);

  auto *component =
      dynamic_cast<PhComponent3d *>(node->createComponent("Component3d"));
  ASSERT_NE(component, nullptr);
  configureScript(*component, "class Follower : Component3d\n"
                              "listprop targets Node3d\n");
  ASSERT_TRUE(component->reloadScript())
      << PhScriptHost::ensure(*component).scriptDiagnostic();

  PhTypeInfo *type = PhTypeRegistry::findType("Follower");
  ASSERT_NE(type, nullptr);
  const PhPropertyInfo *property = type->findProperty("targets");
  ASSERT_NE(property, nullptr);
  // Marked as a list of references, which is what gives the rows a picker and
  // the row itself a + button. Not marked as a single one.
  EXPECT_EQ(property->elementRefType(), PhTypeRegistry::findType("Node3d"));
  EXPECT_EQ(property->refType(), nullptr);

  auto ids = std::make_shared<std::vector<PhVariant>>();
  ids->push_back(PhVariant(first->id()));
  ids->push_back(PhVariant(second->id()));
  ASSERT_TRUE(component->setProperty("targets", PhVariant(ids)));

  // Read back as ids: that is what the panel shows and the file keeps.
  auto stored =
      component->getProperty("targets").getAs<std::vector<PhVariant>>();
  ASSERT_NE(stored, nullptr);
  ASSERT_EQ(stored->size(), 2u);
  EXPECT_EQ(stored->at(0).toString(), first->id());

  // Handed over as the objects, in the same positions.
  component->startNode();
  auto *instance = static_cast<FakeInstance *>(
      PhScriptHost::ensure(*component).scriptInstance());
  ASSERT_NE(instance, nullptr);
  auto handed = instance->members["targets"].getAs<std::vector<PhVariant>>();
  ASSERT_NE(handed, nullptr);
  ASSERT_EQ(handed->size(), 2u);
  EXPECT_EQ(handed->at(1).rawPtr(), static_cast<PhObject *>(second));

  // An id nothing answers to leaves the slot empty rather than shortening the
  // list: the script indexes it and the panel numbers its rows.
  ids->push_back(PhVariant(std::string("gone")));
  ASSERT_TRUE(component->setProperty("targets", PhVariant(ids)));
  handed = instance->members["targets"].getAs<std::vector<PhVariant>>();
  ASSERT_NE(handed, nullptr);
  ASSERT_EQ(handed->size(), 3u);
  EXPECT_FALSE(handed->at(2).isValid());

  component->stopNode();
}

// A dictionary is a list whose rows are named, and it survives a save the same
// way: the engine keys it by text, and the entries carry their own types.
TEST_F(PhScriptClassTest, ADictionaryPropertyIsSavedAndRestored) {
  PhComponent3d component;
  configureScript(component, "class Follower : Component3d\n"
                             "dictprop marks double\n");
  ASSERT_TRUE(component.reloadScript())
      << PhScriptHost::ensure(component).scriptDiagnostic();

  // Empty rather than nothing, for the same reason a list is: both the panel
  // and the archive fill a container in place.
  const auto initial =
      component.getProperty("marks").getAs<std::map<std::string, PhVariant>>();
  ASSERT_NE(initial, nullptr);

  auto marks = std::make_shared<std::map<std::string, PhVariant>>();
  marks->emplace("first", PhVariant(1.5));
  marks->emplace("second", PhVariant(2.5));
  ASSERT_TRUE(component.setProperty("marks", PhVariant(marks)));

  const PhArchive saved =
      PhReflectionArchive::save(&component, component.typeInfo());
  const PhArchive *written = saved.find("marks");
  ASSERT_NE(written, nullptr) << "the dictionary was not written";
  ASSERT_TRUE(written->isObject()) << "an entry is named, not numbered";

  PhComponent3d restored;
  configureScript(restored, "class Follower : Component3d\n"
                            "dictprop marks double\n");
  ASSERT_TRUE(restored.reloadScript());
  PhReflectionArchive::load(&restored, restored.typeInfo(), saved);

  auto read =
      restored.getProperty("marks").getAs<std::map<std::string, PhVariant>>();
  ASSERT_NE(read, nullptr);
  ASSERT_EQ(read->size(), 2u);
  EXPECT_DOUBLE_EQ(read->at("second").toDouble(), 2.5);
}

// A whole scene, saved and read back: the path the editor actually takes.
//
// A component's exported values are properties of a type that does not exist
// until the script behind it is resolved, so what a scene file holds is only
// worth anything if the class is back before the values are applied.
TEST_F(PhScriptClassTest, AScriptedComponentKeepsItsValuesAcrossASceneFile) {
  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  ASSERT_NE(resources, nullptr);
  auto script = resources->create<PhScriptResource>("saved-follower");
  ASSERT_TRUE(script);
  script->setLanguage("fake");
  script->setText("class Follower : Component3d\n"
                  "prop speed 90\n"
                  "listprop marks double\n"
                  "listprop targets Node3d\n"
                  "dictprop named double\n"
                  "dictprop places Node3d\n"
                  "objprop target Node3d\n");
  ASSERT_FALSE(server->classesOfScript(script).empty());

  PhScene3d scene;
  auto *node = scene.createNode("Follower Node");
  ASSERT_NE(node, nullptr);
  auto *component =
      dynamic_cast<PhComponent3d *>(node->createComponent("Component3d"));
  ASSERT_NE(component, nullptr);
  PhScriptHost::ensure(*component)
      .setScriptAsset(PhRef<PhScriptResource>(script));
  ASSERT_TRUE(component->reloadScript())
      << PhScriptHost::ensure(*component).scriptDiagnostic();

  component->setProperty("speed", 33.0);
  auto marks = std::make_shared<std::vector<PhVariant>>();
  marks->push_back(PhVariant(1.5));
  marks->push_back(PhVariant(2.5));
  component->setProperty("marks", PhVariant(marks));

  auto targets = std::make_shared<std::vector<PhVariant>>();
  targets->push_back(PhVariant(node->id()));
  component->setProperty("targets", PhVariant(targets));

  auto named = std::make_shared<std::map<std::string, PhVariant>>();
  named->emplace("first", PhVariant(4.5));
  component->setProperty("named", PhVariant(named));

  auto places = std::make_shared<std::map<std::string, PhVariant>>();
  places->emplace("home", PhVariant(node->id()));
  component->setProperty("places", PhVariant(places));

  component->setProperty("target", node->id());

  const PhArchive saved = PhScene3dArchive::saveScene(scene);

  PhScene3d restored;
  ASSERT_TRUE(PhScene3dArchive::restoreScene(restored, saved));

  PhComponent3d *restoredComponent = nullptr;
  for (auto *child : restored.rootNode()->children())
    for (auto *candidate : child->allComponents())
      if (auto *scripted = dynamic_cast<PhComponent3d *>(candidate))
        restoredComponent = scripted;
  ASSERT_NE(restoredComponent, nullptr) << "the component did not come back";
  EXPECT_EQ(restoredComponent->typeName(), "Follower")
      << "the class was not resolved before its values were applied";

  EXPECT_DOUBLE_EQ(restoredComponent->getProperty("speed").toDouble(), 33.0);
  const PhVariant readMarks = restoredComponent->getProperty("marks");
  const auto readBack = readMarks.getAs<std::vector<PhVariant>>();
  ASSERT_NE(readBack, nullptr);
  ASSERT_EQ(readBack->size(), 2u);
  EXPECT_DOUBLE_EQ(readBack->at(1).toDouble(), 2.5);

  const PhVariant readTargets = restoredComponent->getProperty("targets");
  const auto restoredTargets = readTargets.getAs<std::vector<PhVariant>>();
  ASSERT_NE(restoredTargets, nullptr);
  EXPECT_EQ(restoredTargets->size(), 1u) << "a list of references was lost";

  const PhVariant readNamed = restoredComponent->getProperty("named");
  const auto restoredNamed =
      readNamed.getAs<std::map<std::string, PhVariant>>();
  ASSERT_NE(restoredNamed, nullptr);
  EXPECT_EQ(restoredNamed->size(), 1u) << "a dictionary was lost";

  const PhVariant readPlaces = restoredComponent->getProperty("places");
  const auto restoredPlaces =
      readPlaces.getAs<std::map<std::string, PhVariant>>();
  ASSERT_NE(restoredPlaces, nullptr);
  EXPECT_EQ(restoredPlaces->size(), 1u)
      << "a dictionary of references was lost";

  EXPECT_EQ(restoredComponent->getProperty("target").toString(), node->id())
      << "a single reference was lost";

  resources->destroy("saved-follower");
}

TEST_F(PhScriptClassTest, LifecycleHooksReachTheScript) {
  PhScene3d scene;
  auto *node = scene.createNode("Spinner Node");
  ASSERT_NE(node, nullptr);
  auto *component =
      dynamic_cast<PhComponent3d *>(node->createComponent("Component3d"));
  ASSERT_NE(component, nullptr);
  configureScript(*component, kSpinner);
  ASSERT_TRUE(component->reloadScript())
      << PhScriptHost::ensure(*component).scriptDiagnostic();

  // Nothing runs until the scene does, so there is no object yet.
  EXPECT_EQ(PhScriptHost::ensure(*component).scriptInstance(), nullptr);

  component->startNode();
  auto *instance = static_cast<FakeInstance *>(
      PhScriptHost::ensure(*component).scriptInstance());
  ASSERT_NE(instance, nullptr) << "starting has to build the object";

  component->updateNode(0.25);

  // The engine's own spelling. A real language translates it -- Python looks
  // for on_start, C# for OnStart -- but the fake one has no convention of its
  // own, so what arrives here is the name the engine asked for.
  EXPECT_EQ(instance->callCounts["onStart"], 1);
  EXPECT_EQ(instance->callCounts["onUpdate"], 1);
  EXPECT_DOUBLE_EQ(instance->lastDelta, 0.25);

  component->stopNode();
}

TEST_F(PhScriptClassTest, SerializesUnderTheScriptClassName) {
  PhComponent3d component;
  configureScript(component, kSpinner);
  ASSERT_TRUE(component.reloadScript());
  component.setProperty("speed", 12.5);

  const PhArchive node =
      PhReflectionArchive::save(&component, component.typeInfo());
  const PhArchive *typeNode = node.find("__type");
  ASSERT_NE(typeNode, nullptr);
  EXPECT_EQ(typeNode->asString(), "Spinner");

  // Where the script came from is written too, so a restore can rebuild the
  // instance before the script's own values are applied. One table rather than
  // five loose keys: the object holds one value that knows what it is, and an
  // object with no script writes nothing at all.
  const PhArchive *script = node.find("script");
  ASSERT_NE(script, nullptr);
  EXPECT_NE(script->find("asset"), nullptr);
}

TEST_F(PhScriptClassTest, RedefiningAClassKeepsItsTypeObject) {
  ASSERT_TRUE(server->loadModule("fake", sourceOf(kSpinner)).success);
  PhTypeInfo *before = PhTypeRegistry::findType("Spinner");
  ASSERT_NE(before, nullptr);

  const char *changed = "class Spinner : Component3d\n"
                        "prop speed 90\n"
                        "prop radius 3\n";
  ASSERT_TRUE(server->loadModule("fake", sourceOf(changed)).success);

  PhTypeInfo *after = PhTypeRegistry::findType("Spinner");
  // Same object: a live scene holds this pointer.
  EXPECT_EQ(after, before);
  EXPECT_NE(after->findProperty("radius"), nullptr);
  // The method that is gone from the source is gone from the type.
  EXPECT_EQ(after->findMethod("onUpdate"), nullptr);
}

// A module is loaded again by every scene that opens and every folder the asset
// browser expands, while running scenes read the type on their own threads.
// Rewriting it in place when nothing changed tore a property name out from
// under a scene publishing its objects.
TEST_F(PhScriptClassTest, LoadingAnUnchangedModuleLeavesTheTypeAlone) {
  ASSERT_TRUE(server->loadModule("fake", sourceOf(kSpinner)).success);
  PhTypeInfo *type = PhTypeRegistry::findType("Spinner");
  ASSERT_NE(type, nullptr);
  // A rewrite rebuilds the property, so a mark left on it says whether one
  // happened.
  type->findProperty("speed")->setMetadata("test.mark", true);

  ASSERT_TRUE(server->loadModule("fake", sourceOf(kSpinner)).success);
  ASSERT_NE(type->findProperty("speed"), nullptr);
  EXPECT_TRUE(type->findProperty("speed")->metadata().contains("test.mark"))
      << "an unchanged class rewrote its type";

  const char *changed = "class Spinner : Component3d\n"
                        "prop speed 45\n"
                        "method onStart\n"
                        "method onUpdate\n";
  ASSERT_TRUE(server->loadModule("fake", sourceOf(changed)).success);
  ASSERT_NE(type->findProperty("speed"), nullptr);
  EXPECT_FALSE(type->findProperty("speed")->metadata().contains("test.mark"))
      << "a changed default did not reach the type";
}

TEST_F(PhScriptClassTest, ClassesDroppedFromAModuleAreUnregistered) {
  const char *two = "class Spinner : Component3d\n"
                    "prop speed 90\n"
                    "class Follower : Component3d\n"
                    "prop distance 2\n";
  ASSERT_TRUE(server->loadModule("fake", sourceOf(two)).success);
  ASSERT_NE(PhTypeRegistry::findType("Follower"), nullptr);

  ASSERT_TRUE(server->loadModule("fake", sourceOf(kSpinner)).success);
  EXPECT_EQ(PhTypeRegistry::findType("Follower"), nullptr);
  EXPECT_NE(PhTypeRegistry::findType("Spinner"), nullptr);
}

TEST_F(PhScriptClassTest, AFailedReloadLeavesTheLiveTypeAlone) {
  ASSERT_TRUE(server->loadModule("fake", sourceOf(kSpinner)).success);
  PhTypeInfo *before = PhTypeRegistry::findType("Spinner");
  ASSERT_NE(before, nullptr);

  const PhScriptModuleResult failed =
      server->loadModule("fake", sourceOf("error\n"));
  EXPECT_FALSE(failed.success);
  EXPECT_FALSE(failed.diagnostic.empty());

  // A typo must not take the scene down with it.
  EXPECT_EQ(PhTypeRegistry::findType("Spinner"), before);
  EXPECT_NE(before->findProperty("speed"), nullptr);
}

TEST_F(PhScriptClassTest, ReattachCarriesExportedStateAcrossANewInstance) {
  PhComponent3d component;
  configureScript(component, kSpinner);
  ASSERT_TRUE(component.reloadScript());
  component.setProperty("speed", 33.0);
  // A reload only rebuilds what was already running, so this is about a
  // component mid-play.
  ASSERT_TRUE(PhScriptHost::ensure(component).attachScript());

  ASSERT_NE(language->lastDomain, nullptr);
  const size_t built = language->lastDomain->instances.size();

  ASSERT_TRUE(PhScriptHost::ensure(component).reattachScript());

  // A second instance really was constructed -- comparing pointers would not
  // prove it, since freeing the first frees its address for reuse.
  EXPECT_EQ(language->lastDomain->instances.size(), built + 1);
  // ...and the exported value survived the swap.
  EXPECT_DOUBLE_EQ(component.getProperty("speed").toDouble(), 33.0);
}

TEST_F(PhScriptClassTest, AnUnscriptedComponentIsStillItself) {
  PhComponent3d component;
  EXPECT_EQ(component.typeName(), "Component3d");
  EXPECT_EQ(PhScriptHost::ensure(component).scriptInstance(), nullptr);
  // Nothing to run, and nothing breaks.
  component.startNode();
  component.updateNode(0.1);
  component.stopNode();
}

// ============================================================================
// Dropping a script asset onto a node. The class becomes the component; a
// script with several classes is rejected until one is named, which is what
// makes the editor ask instead of guessing.
// ============================================================================

TEST_F(PhScriptClassTest, DroppingASingleClassScriptMakesThatComponent) {
  auto *drops = PhEngine::instance().findSubsystem<PhDropServer>();
  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  ASSERT_NE(drops, nullptr);
  ASSERT_NE(resources, nullptr);

  auto script = resources->create<PhScriptResource>("drop-single-class");
  ASSERT_TRUE(script);
  script->setLanguage("fake");
  script->setText(kSpinner);

  PhDropPayload payload;
  payload.kind = PhDropPayload::Kind::Object;
  payload.typeName = "ScriptResource";
  payload.objectId = script->id();

  EXPECT_TRUE(drops->canAccept(PhDropTarget::Component, payload));

  PhDropOutcome outcome = drops->resolve(PhDropTarget::Component, payload);
  ASSERT_TRUE(outcome.component);
  EXPECT_EQ(outcome.component->name(), "Spinner");

  // An ordinary component carrying a script, not a class made for the purpose.
  PhScriptHost *host = PhScriptHost::find(*outcome.component);
  ASSERT_NE(host, nullptr);
  EXPECT_EQ(host->scriptClass(), "Spinner");
  EXPECT_EQ(host->scriptAsset().get(), script.get());

  resources->destroy("drop-single-class");
}

TEST_F(PhScriptClassTest, DroppingAMultiClassScriptNeedsAChoice) {
  auto *drops = PhEngine::instance().findSubsystem<PhDropServer>();
  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  ASSERT_NE(drops, nullptr);
  ASSERT_NE(resources, nullptr);

  auto script = resources->create<PhScriptResource>("drop-multi-class");
  ASSERT_TRUE(script);
  script->setLanguage("fake");
  script->setText("class Spinner : Component3d\n"
                  "prop speed 90\n"
                  "class Follower : Component3d\n"
                  "prop distance 2\n");

  PhDropPayload payload;
  payload.kind = PhDropPayload::Kind::Object;
  payload.typeName = "ScriptResource";
  payload.objectId = script->id();

  // Ambiguous: nothing is produced rather than an arbitrary class.
  PhDropOutcome ambiguous = drops->resolve(PhDropTarget::Component, payload);
  EXPECT_FALSE(ambiguous.component);

  PhDropSlot slot;
  slot.scriptClassName = "Follower";
  PhDropOutcome chosen = drops->resolve(PhDropTarget::Component, payload, slot);
  ASSERT_TRUE(chosen.component);
  EXPECT_EQ(chosen.component->name(), "Follower");

  resources->destroy("drop-multi-class");
}

TEST_F(PhScriptClassTest, DroppingOntoA2dNodeMakesA2dComponent) {
  auto *drops = PhEngine::instance().findSubsystem<PhDropServer>();
  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  ASSERT_NE(drops, nullptr);
  ASSERT_NE(resources, nullptr);

  auto script = resources->create<PhScriptResource>("drop-2d-class");
  ASSERT_TRUE(script);
  script->setLanguage("fake");
  script->setText("class Mover : LayerComponent\nprop speed 1\n");

  PhDropPayload payload;
  payload.kind = PhDropPayload::Kind::Object;
  payload.typeName = "ScriptResource";
  payload.objectId = script->id();

  PhDropSlot layerSlot;
  layerSlot.componentBase = "LayerComponent";
  PhDropOutcome outcome =
      drops->resolve(PhDropTarget::Component, payload, layerSlot);
  ASSERT_TRUE(dynamic_cast<PhLayerComponent *>(outcome.component.get()));
  EXPECT_EQ(outcome.component->name(), "Mover");

  PhScriptType::undefine("Mover");
  resources->destroy("drop-2d-class");
}

// ============================================================================
// Hot reload: editing a script's file rebuilds its objects in place, keeping
// their exported values, and a broken edit changes nothing but the diagnostic.
// ============================================================================

namespace {

std::filesystem::path writeScriptFile(const std::string &name,
                                      const std::string &code) {
  const auto path = std::filesystem::temp_directory_path() / name;
  std::ofstream file(path, std::ios::binary | std::ios::trunc);
  file << code;
  return path;
}

} // namespace

// An asset-backed component is the real hot-reload path: the module is the
// asset's, and loading it puts the file under the watcher.
TEST_F(PhScriptClassTest, ReloadingAModuleRebuildsItsLiveObjects) {
  const auto path = writeScriptFile("phantom-reload-spinner.fake", kSpinner);

  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  ASSERT_NE(resources, nullptr);
  auto script = resources->create<PhScriptResource>("reload-spinner");
  ASSERT_TRUE(script);
  script->setLanguage("fake");
  script->setSourcePath(PhFilePath::toUtf8(path));
  script->setText(kSpinner);

  PhComponent3d component;
  PhScriptHost::ensure(component).setScriptAsset(
      PhRef<PhScriptResource>(script));
  ASSERT_TRUE(component.reloadScript())
      << PhScriptHost::ensure(component).scriptDiagnostic();
  ASSERT_TRUE(component.setProperty("speed", 55.0));

  const std::string assetModule = "asset:" + script->id();

  // A different definition lands on disk.
  writeScriptFile("phantom-reload-spinner.fake", "class Spinner : Component3d\n"
                                                 "prop speed 90\n"
                                                 "prop radius 4\n");
  server->queueReload(assetModule);

  EXPECT_EQ(server->processReloads(), 1u);

  PhTypeInfo *type = PhTypeRegistry::findType("Spinner");
  ASSERT_NE(type, nullptr);
  EXPECT_NE(type->findProperty("radius"), nullptr);
  // The value the user had set survives the class being recompiled.
  EXPECT_DOUBLE_EQ(component.getProperty("speed").toDouble(), 55.0);

  resources->destroy("reload-spinner");
  std::filesystem::remove(path);
}

TEST_F(PhScriptClassTest, LoadingAnAssetScriptPutsItUnderTheWatcher) {
  const auto path = writeScriptFile("phantom-watched-spinner.fake", kSpinner);

  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  ASSERT_NE(resources, nullptr);
  auto script = resources->create<PhScriptResource>("watched-spinner");
  ASSERT_TRUE(script);
  script->setLanguage("fake");
  script->setSourcePath(PhFilePath::toUtf8(path));
  script->setText(kSpinner);

  PhComponent3d component;
  PhScriptHost::ensure(component).setScriptAsset(
      PhRef<PhScriptResource>(script));
  ASSERT_TRUE(component.reloadScript())
      << PhScriptHost::ensure(component).scriptDiagnostic();

  // Editing the file is enough: nothing had to ask for the watch.
  writeScriptFile("phantom-watched-spinner.fake",
                  "class Spinner : Component3d\nprop speed 1\n");
  std::filesystem::last_write_time(
      path,
      std::filesystem::file_time_type::clock::now() + std::chrono::seconds(2));

  size_t reloaded = 0;
  for (int i = 0; i < 50 && reloaded == 0; ++i) {
    server->pollWatchedFiles();
    reloaded = server->processReloads();
    if (reloaded == 0)
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  EXPECT_EQ(reloaded, 1u);

  resources->destroy("watched-spinner");
  std::filesystem::remove(path);
}

TEST_F(PhScriptClassTest, ABrokenReloadKeepsTheRunningObjects) {
  const auto path = writeScriptFile("phantom-reload-broken.fake", kSpinner);

  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  ASSERT_NE(resources, nullptr);
  auto script = resources->create<PhScriptResource>("reload-broken");
  ASSERT_TRUE(script);
  script->setLanguage("fake");
  script->setSourcePath(PhFilePath::toUtf8(path));
  script->setText(kSpinner);

  PhComponent3d component;
  PhScriptHost::ensure(component).setScriptAsset(
      PhRef<PhScriptResource>(script));
  ASSERT_TRUE(component.reloadScript());
  ASSERT_TRUE(component.setProperty("speed", 77.0));

  writeScriptFile("phantom-reload-broken.fake", "error\n");
  server->queueReload("asset:" + script->id());

  // Nothing was reloaded, and nothing was lost.
  EXPECT_EQ(server->processReloads(), 0u);
  EXPECT_NE(PhTypeRegistry::findType("Spinner"), nullptr);
  EXPECT_EQ(component.typeName(), "Spinner");
  EXPECT_DOUBLE_EQ(component.getProperty("speed").toDouble(), 77.0);

  resources->destroy("reload-broken");
  std::filesystem::remove(path);
}

TEST_F(PhScriptClassTest, TheWatcherReportsAnEditedFile) {
  const auto path = writeScriptFile("phantom-watch-target.fake", "first");

  PhFileWatcher watcher;
  ASSERT_TRUE(watcher.watch(PhFilePath::toUtf8(path)));
  EXPECT_EQ(watcher.watchCount(), 1u);
  // Starting to watch is not a change.
  EXPECT_TRUE(watcher.poll().empty());

  // The timestamp is what the watcher compares, and its resolution is coarse
  // enough that a rewrite in the same instant would look identical.
  std::filesystem::last_write_time(
      path,
      std::filesystem::file_time_type::clock::now() + std::chrono::seconds(2));

  std::vector<PhFileEvent> events;
  for (int i = 0; i < 50 && events.empty(); ++i) {
    events = watcher.poll();
    if (events.empty())
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }

  ASSERT_EQ(events.size(), 1u);
  EXPECT_EQ(events.front().path, PhFilePath::toUtf8(path));
  EXPECT_EQ(events.front().change, PhFileChange::Modified);

  std::filesystem::remove(path);
}

// The contract: a script runs when the scene runs, and not before. Loading a
// scene, editing a property or saving a file must not execute anything.
TEST_F(PhScriptClassTest, LoadingAComponentBindsTheClassWithoutRunningIt) {
  PhScene3d scene;
  auto *node = scene.createNode("Spinner Node");
  ASSERT_NE(node, nullptr);
  auto *component =
      dynamic_cast<PhComponent3d *>(node->createComponent("Component3d"));
  ASSERT_NE(component, nullptr);
  configureScript(*component, kSpinner);

  component->loadNode();

  // The class is bound -- the object knows what it is and shows its members --
  // but no instance was built, so none of the script ran.
  EXPECT_EQ(component->typeName(), "Spinner");
  EXPECT_EQ(PhScriptHost::ensure(*component).scriptInstance(), nullptr);
  ASSERT_NE(language->lastDomain, nullptr) << "the class was never resolved";
  EXPECT_TRUE(language->lastDomain->instances.empty());
  EXPECT_DOUBLE_EQ(component->getProperty("speed").toDouble(), 90.0);
}

// Exported values are the object's own data, editable and saved with nothing
// running, and they are what a new instance starts from.
TEST_F(PhScriptClassTest,
       AuthoredValuesSurviveWithoutAnInstanceAndSeedTheNewOne) {
  PhComponent3d component;
  configureScript(component, kSpinner);
  ASSERT_TRUE(component.reloadScript());
  ASSERT_EQ(PhScriptHost::ensure(component).scriptInstance(), nullptr);

  // Edited while nothing is running, which is the normal case.
  EXPECT_TRUE(component.setProperty("speed", 12.5));
  EXPECT_DOUBLE_EQ(component.getProperty("speed").toDouble(), 12.5);

  component.startNode();
  auto *instance = PhScriptHost::ensure(component).scriptInstance();
  ASSERT_NE(instance, nullptr);
  EXPECT_DOUBLE_EQ(instance->get("speed").toDouble(), 12.5)
      << "the object did not start from the authored value";

  // What the script does to the value while running is its business...
  instance->set("speed", 999.0);
  EXPECT_DOUBLE_EQ(component.getProperty("speed").toDouble(), 999.0);

  // ...and stopping puts the authored value back, so playing a scene leaves it
  // as it was found.
  component.stopNode();
  EXPECT_EQ(PhScriptHost::ensure(component).scriptInstance(), nullptr);
  EXPECT_DOUBLE_EQ(component.getProperty("speed").toDouble(), 12.5);
}

// A save reaches every host of the class. The ones that are not running must
// stay not running -- this is the path that used to execute a script simply
// because its file was written.
TEST_F(PhScriptClassTest, ReloadingDoesNotStartAnIdleComponent) {
  PhComponent3d component;
  configureScript(component, kSpinner);
  ASSERT_TRUE(component.reloadScript());

  ASSERT_NE(language->lastDomain, nullptr);
  const size_t before = language->lastDomain->instances.size();

  EXPECT_TRUE(PhScriptHost::ensure(component).reattachScript());

  EXPECT_EQ(PhScriptHost::ensure(component).scriptInstance(), nullptr);
  EXPECT_EQ(language->lastDomain->instances.size(), before)
      << "a reload built an object for a component that was not running";
}

// Add Component works from a type name alone, so a script class has to be
// creatable that way like any native component -- and what comes out has to
// already know which script it is, or it would be an empty host.
TEST_F(PhScriptClassTest, AScriptClassCanBeCreatedByName) {
  // Held by the resource server, which is where a class created by name finds
  // the asset that holds it.
  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  ASSERT_NE(resources, nullptr);
  auto script = resources->create<PhScriptResource>("addable-spinner");
  ASSERT_TRUE(script);
  script->setLanguage("fake");
  script->setText(kSpinner);
  ASSERT_FALSE(server->classesOfScript(script).empty());

  PhTypeInfo *type = PhTypeRegistry::findType("Spinner");
  ASSERT_NE(type, nullptr);
  // The menu lists what it can construct; a class with no constructor would
  // simply never appear.
  ASSERT_GT(type->constructorCount(), 0u)
      << "the class cannot be created by name";

  PhVariant created = type->create();
  auto object = std::static_pointer_cast<PhObject>(created.objectRef());
  auto *component = dynamic_cast<PhComponent3d *>(object.get());
  ASSERT_NE(component, nullptr);

  // It is the script's type, with the script's members, and still nothing has
  // run.
  EXPECT_EQ(component->typeName(), "Spinner");
  EXPECT_EQ(PhScriptHost::ensure(*component).scriptClass(), "Spinner");
  EXPECT_EQ(PhScriptHost::ensure(*component).scriptInstance(), nullptr);
  EXPECT_DOUBLE_EQ(component->getProperty("speed").toDouble(), 90.0);

  resources->destroy("addable-spinner");
}

// The way back to the file. A scripted component reports the script class as
// its type, and the panel lists a type's own properties -- so anything the host
// declares, this reference included, is invisible from the component unless the
// class carries it.
TEST_F(PhScriptClassTest, AScriptedComponentShowsWhichAssetItCameFrom) {
  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  ASSERT_NE(resources, nullptr);
  auto script = resources->create<PhScriptResource>("shown-spinner");
  ASSERT_TRUE(script);
  script->setLanguage("fake");
  script->setText(kSpinner);
  ASSERT_FALSE(server->classesOfScript(script).empty());

  PhComponent3d component;
  PhScriptHost::ensure(component).setScriptAsset(
      PhRef<PhScriptResource>(script));
  ASSERT_TRUE(component.reloadScript())
      << PhScriptHost::ensure(component).scriptDiagnostic();

  PhTypeInfo *type = component.typeInfo();
  ASSERT_NE(type, nullptr);
  EXPECT_EQ(type->name(), "Spinner");

  const PhPropertyInfo *reference = type->findProperty("script");
  ASSERT_NE(reference, nullptr) << "no way back to the asset";
  // Declared as a reference, which is what makes the panel draw a field that
  // can be followed rather than a line of text.
  EXPECT_EQ(reference->refType(), PhTypeRegistry::findType("ScriptResource"));

  // Read-only on purpose: pointing it elsewhere would change what the
  // component is, not what one of its fields holds.
  EXPECT_TRUE(reference->isReadOnly());

  // And it really points at the asset the component is running.
  const PhVariant value = component.getProperty("script");
  ASSERT_TRUE(value.isValid());
  auto referenced =
      std::static_pointer_cast<PhScriptResource>(value.objectRef());
  ASSERT_NE(referenced, nullptr);
  EXPECT_EQ(referenced->id(), script->id());

  // It survives a reload, which clears the class's own members.
  ASSERT_TRUE(component.reloadScript());
  EXPECT_NE(component.typeInfo()->findProperty("script"), nullptr);

  resources->destroy("shown-spinner");
}

// --- Missing scripts -------------------------------------------------------
//
// Three ways an object ends up bound to a script that is not there, all landing
// in the same state: the component stays on the node, keeps its reference, and
// says what is wrong. Unity calls it a missing script; the alternative is a
// component that silently disappears or, worse, one still reporting a type
// whose PhTypeInfo has been freed.

// Deleting the asset has to take the class with it. Left registered it goes on
// standing in Add Component and in every type list, offering a script the
// project no longer has.
TEST_F(PhScriptClassTest, DeletingAScriptAssetTakesItsClassWithIt) {
  namespace fs = std::filesystem;
  auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  ASSERT_NE(assets, nullptr);

  const fs::path root =
      fs::temp_directory_path() / "ph_script_class_test_delete";
  fs::remove_all(root);
  fs::create_directories(root / "assets");
  PhFilePath::setProjectRoot(root);

  const fs::path assetFile = root / "assets" / "Spinner.asset";
  ASSERT_TRUE(assets->createAsset("ScriptResource", assetFile.string()));

  // The language is set on the opened resource rather than chosen by extension:
  // which extension a fresh script asset gets depends on what is registered,
  // and this test is about deletion, not about that.
  auto script = std::dynamic_pointer_cast<PhScriptResource>(
      assets->openAsset(assetFile.string()));
  ASSERT_NE(script, nullptr);
  script->setLanguage("fake");
  script->setText(kSpinner);
  ASSERT_FALSE(server->classesOfScript(script).empty());
  ASSERT_NE(PhTypeRegistry::findType("Spinner"), nullptr);

  PhComponent3d component;
  PhScriptHost::ensure(component).setScriptAsset(
      PhRef<PhScriptResource>(script));
  ASSERT_TRUE(component.reloadScript())
      << PhScriptHost::ensure(component).scriptDiagnostic();
  ASSERT_EQ(component.typeName(), "Spinner");

  ASSERT_TRUE(assets->deleteAsset(assetFile.string()));

  EXPECT_EQ(PhTypeRegistry::findType("Spinner"), nullptr)
      << "the class outlived the file that defined it";
  // The component is still here, and is honest about what happened. Reporting
  // the host type again is the point: the script's PhTypeInfo is gone, so a
  // component still handing it out would be handing out freed memory.
  EXPECT_EQ(component.typeName(), "Component3d");
  EXPECT_TRUE(PhScriptHost::ensure(component).scriptMissing());
  EXPECT_FALSE(PhScriptHost::ensure(component).scriptDiagnostic().empty());

  // And it cannot quietly come back: the resource object outlives the file, so
  // a component still holding it would redefine the class from the deleted
  // script's text the next time anything asked.
  EXPECT_FALSE(component.reloadScript());
  EXPECT_EQ(PhTypeRegistry::findType("Spinner"), nullptr);

  fs::remove_all(root);
}

// The same thing without deleting anything: an edit that removes the class from
// a file it shared. The type object is freed when the class is undefined, so a
// component still reporting it would be handing out freed memory the next time
// anything asked what it is -- and everything asks, constantly.
TEST_F(PhScriptClassTest, AClassDroppedByAnEditIsLetGoOfByItsObjects) {
  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  ASSERT_NE(resources, nullptr);
  auto script = resources->create<PhScriptResource>("two-class-spinner");
  ASSERT_TRUE(script);
  script->setLanguage("fake");
  script->setText("class Spinner : Component3d\n"
                  "prop speed 90\n"
                  "class Follower : Component3d\n"
                  "prop speed 5\n");
  ASSERT_EQ(server->classesOfScript(script).size(), 2u);

  PhComponent3d component;
  PhScriptHost::ensure(component).setScriptAsset(
      PhRef<PhScriptResource>(script));
  PhScriptHost::ensure(component).setScriptClass("Follower");
  ASSERT_TRUE(component.reloadScript())
      << PhScriptHost::ensure(component).scriptDiagnostic();
  ASSERT_EQ(component.typeName(), "Follower");

  // The file is saved with Follower gone. Spinner is untouched and must stay.
  script->setText("class Spinner : Component3d\nprop speed 90\n");
  ASSERT_EQ(server->classesOfScript(script).size(), 1u);
  EXPECT_EQ(PhTypeRegistry::findType("Follower"), nullptr);
  EXPECT_NE(PhTypeRegistry::findType("Spinner"), nullptr);

  EXPECT_EQ(PhScriptHost::ensure(component).type(), nullptr)
      << "the freed type was kept";
  EXPECT_EQ(component.typeName(), "Component3d");
  EXPECT_TRUE(PhScriptHost::ensure(component).scriptMissing());
  EXPECT_FALSE(PhScriptHost::ensure(component).scriptDiagnostic().empty());

  resources->destroy("two-class-spinner");
}

// A script that does not compile still attaches. Refusing the drop leaves the
// author with nothing on the node and nowhere the error is written down; this
// way the component is there, wrong, and says so.
TEST_F(PhScriptClassTest, AScriptThatDoesNotCompileStillAttaches) {
  auto *drops = PhEngine::instance().findSubsystem<PhDropServer>();
  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  ASSERT_NE(drops, nullptr);
  ASSERT_NE(resources, nullptr);

  auto script = resources->create<PhScriptResource>("broken-spinner");
  ASSERT_TRUE(script);
  script->setLanguage("fake");
  script->setText("error\n");
  ASSERT_TRUE(server->classesOfScript(script).empty());

  PhDropPayload payload;
  payload.kind = PhDropPayload::Kind::Object;
  payload.typeName = "ScriptResource";
  payload.objectId = script->id();

  const PhDropOutcome outcome =
      drops->resolve(PhDropTarget::Component, payload, {});
  ASSERT_NE(outcome.component, nullptr) << "the drop was refused";

  auto *component = dynamic_cast<PhComponent3d *>(outcome.component.get());
  ASSERT_NE(component, nullptr);
  EXPECT_EQ(PhScriptHost::ensure(*component).scriptAsset().shared(), script);
  EXPECT_TRUE(PhScriptHost::ensure(*component).scriptMissing());
  EXPECT_FALSE(component->reloadScript());
  EXPECT_FALSE(PhScriptHost::ensure(*component).scriptDiagnostic().empty())
      << "nothing tells the author why";

  resources->destroy("broken-spinner");
}

// ...and fixing the script puts it right, without the user touching the node.
// The host cannot be found by class name -- not having one is its whole
// problem -- so the reload has to look for it another way.
TEST_F(PhScriptClassTest, AMissingScriptResolvesAgainOnceItCompiles) {
  const auto path = writeScriptFile("phantom-fixable-spinner.fake", "error\n");

  auto *resources = PhEngine::instance().findSubsystem<PhResourceServer>();
  ASSERT_NE(resources, nullptr);
  auto script = resources->create<PhScriptResource>("fixable-spinner");
  ASSERT_TRUE(script);
  script->setLanguage("fake");
  script->setSourcePath(PhFilePath::toUtf8(path));
  script->setText("error\n");

  PhComponent3d component;
  PhScriptHost::ensure(component).setScriptAsset(
      PhRef<PhScriptResource>(script));
  EXPECT_FALSE(component.reloadScript());
  ASSERT_TRUE(PhScriptHost::ensure(component).scriptMissing());

  // Fixed on disk, and reloaded the way a save reloads it. A module that never
  // compiled has to be tracked all the same, or this queue entry would be
  // dropped for a module nothing recognises.
  writeScriptFile("phantom-fixable-spinner.fake", kSpinner);
  server->queueReload("asset:" + script->id());
  EXPECT_EQ(server->processReloads(), 1u);

  EXPECT_FALSE(PhScriptHost::ensure(component).scriptMissing());
  EXPECT_EQ(component.typeName(), "Spinner");
  EXPECT_TRUE(PhScriptHost::ensure(component).scriptDiagnostic().empty());

  resources->destroy("fixable-spinner");
  std::filesystem::remove(path);
}
