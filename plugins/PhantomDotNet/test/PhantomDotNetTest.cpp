#include <PhEngine.hpp>
#include <asset/PhAssetMeta.hpp>
#include <asset/PhAssetServer.hpp>
#include <core/PhBase64.hpp>
#include <core/PhLog.hpp>
#include <core/PhObjectMeta.hpp>
#include <graph/PhGraphNode.hpp>
#include <graph/PhGraphPort.hpp>
#include <math/PhVector.hpp>
#include <network/PhHttpServer.hpp>
#include <os/PhProcess.hpp>
#include <reflection/PhMeta.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhSignalInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/script/PhScriptResource.hpp>
#include <scene/3d/PhComponent3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scripting/PhScriptClass.hpp>
#include <scripting/PhScriptDomain.hpp>
#include <scripting/PhScriptHost.hpp>
#include <scripting/PhScriptInstance.hpp>
#include <scripting/PhScriptMeta.hpp>
#include <scripting/PhScriptPackageServer.hpp>
#include <scripting/PhScriptStubGenerator.hpp>
#include <scripting/PhScriptType.hpp>
#include <scripting/PhScriptingServer.hpp>
#include <settings/PhCredentialSettings.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhCSharpProject.hpp"
#include "PhTestScripts.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cstdlib>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <mutex>
#include <random>
#include <ranges>
#include <thread>

#include <gtest/gtest.h>

namespace fs = std::filesystem;

namespace {

// A project of its own, so a compile here cannot disturb the user's -- nor
// another test's: they run as parallel processes, and gtest's seed is the
// clock, which several of them read in the same millisecond.
fs::path makeProject() {
  const fs::path root = fs::temp_directory_path() / "PhantomDotNetTest" /
                        std::to_string(std::random_device{}());
  fs::remove_all(root);
  fs::create_directories(root / "assets");

  std::ofstream project(root / "phantom.toml");
  project << "[paths]\nassets = 'assets'\n\n"
          << "[phantom]\nname = 'PhantomDotNetTest'\n";
  return root;
}

void writeScript(const fs::path &path, const std::string &code) {
  fs::create_directories(path.parent_path());
  std::ofstream file(path);
  file << code;
}

// Closed again on return: a file still open here cannot be removed on Windows.
std::string readScript(const fs::path &path) {
  std::ifstream file(path);
  return {std::istreambuf_iterator<char>(file),
          std::istreambuf_iterator<char>()};
}

const char *kSpinner = R"(using PhantomEngine;
using PhantomEngine.Scene3d;

public class Spinner : PhComponent3d
{
    [Export] public double Speed = 2.5;
    [Export] public string Label = "idle";

    public double Advance(double delta)
    {
        Speed += delta;
        return Speed;
    }
}
)";

} // namespace

class PhantomDotNetTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::instance().initialize());
    projectRoot = makeProject();
    ASSERT_NE(PhEngine::instance().openProject(projectRoot.string()), nullptr);
  }

  static void TearDownTestSuite() {
    PhEngine::instance().finalize();
    std::error_code ec;
    fs::remove_all(projectRoot, ec);
  }

  void SetUp() override {
    scripting = PhEngine::instance().findSubsystem<PhScriptingServer>();
    // Skipping is right when the plugin was never built, and wrong when it
    // loaded and then failed to register: that is a broken build reporting
    // itself as a clean run. The plugin's settings type exists only if the
    // plugin loaded, so it tells the two apart.
    const bool pluginLoaded =
        PhTypeRegistry::findType("CSharpEditorSettings") != nullptr;
    if (!scripting || !scripting->hasLanguage("csharp")) {
      ASSERT_FALSE(pluginLoaded)
          << "the DotNet plugin loaded but registered no language -- the "
             "bridge did not answer";
      GTEST_SKIP() << "C# scripting is not available in this build";
    }
    domain = scripting->domain("csharp");
    ASSERT_NE(domain, nullptr);
  }

  // A script asset held only in memory has no file to be deleted, so nothing
  // takes it out of the build; left there, the next test to declare the same
  // class would not compile.
  void TearDown() override {
    if (!domain)
      return;
    for (const std::string &moduleId : domain->moduleIds())
      if (moduleId.starts_with("asset:"))
        scripting->unloadModule("csharp", moduleId);
  }

  static fs::path projectRoot;
  PhScriptingServer *scripting = nullptr;
  std::shared_ptr<PhScriptDomain> domain;
};

fs::path PhantomDotNetTest::projectRoot;

TEST_F(PhantomDotNetTest, ClaimsTheCSharpExtension) {
  EXPECT_EQ(scripting->getLanguageForExtension(".cs"), "csharp");
  EXPECT_EQ(scripting->getLanguageForPath("assets/scripts/Spinner.cs"),
            "csharp");

  // Registering the language has to reach the asset type too, or a C# script
  // could never be made from the asset browser.
  PhTypeInfo *type = PhTypeRegistry::findType("ScriptResource");
  ASSERT_NE(type, nullptr);
  EXPECT_NE(type->meta(PhMeta::Extensions).find("cs"), std::string::npos);
  const PhPropertyInfo *sourcePath = type->findProperty("sourcePath");
  ASSERT_NE(sourcePath, nullptr);
  EXPECT_NE(sourcePath->meta(PhMeta::PathFilter).find("*.cs"),
            std::string::npos);
}

TEST_F(PhantomDotNetTest, CreatesACSharpScriptAsset) {
  auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  ASSERT_NE(assets, nullptr);

  // Asking for C# has to produce a .cs, not the type's first format -- which is
  // what "New Script always makes Python" was.
  const fs::path assetPath = projectRoot / "assets" / "New Script.asset";
  ASSERT_TRUE(assets->createAsset("ScriptResource", assetPath.string(), ".cs"));

  const fs::path source = projectRoot / "assets" / "New Script.cs";
  ASSERT_TRUE(fs::exists(source)) << "no .cs file beside the asset";

  const std::string text = readScript(source);
  // The asset's name is not a C# identifier, so the template has to make one.
  EXPECT_NE(text.find("public class NewScript : PhComponent3d"),
            std::string::npos)
      << text;

  // And what it wrote has to compile and be attachable.
  PhScriptModuleSource module;
  module.id = "New Script";
  module.code = text;
  module.path = source.string();
  const PhScriptModuleResult result = domain->loadModule(module);
  ASSERT_TRUE(result.success) << result.diagnostic;
  ASSERT_EQ(result.classes.size(), 1u);
  EXPECT_EQ(result.classes.front().name, "NewScript");

  fs::remove(source);
  fs::remove(assetPath);
  domain->unloadModule("New Script");
}

// Every base the engine hosts, in C#, from the template the editor writes.
//
// GraphNode could not be extended from C# at all: the generator kept its own
// list of which types a script may extend, that list had two entries, and a
// type missing from it got a protected constructor and no lifecycle methods --
// so `: PhGraphNode` was CS0122 and there was nothing to override anyway. The
// list is the registry now, and this walks whatever it holds.
TEST_F(PhantomDotNetTest, ANewScriptCompilesForEveryScriptableBase) {
  auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  ASSERT_NE(assets, nullptr);

  const std::vector<std::string> bases = PhScriptType::allowedBaseTypes();
  ASSERT_FALSE(bases.empty());
  for (const char *shipped : {"LayerComponent", "Component3d", "GraphNode",
                              "AsyncGraphNode", "Layer", "Node3d"})
    EXPECT_NE(std::ranges::find(bases, shipped), bases.end()) << shipped;

  for (const std::string &base : bases) {
    const std::string name = "New " + base;
    const fs::path assetPath = projectRoot / "assets" / (name + ".asset");
    ASSERT_TRUE(
        assets->createAsset("ScriptResource", assetPath.string(), ".cs", base))
        << base;

    const fs::path source = projectRoot / "assets" / (name + ".cs");
    ASSERT_TRUE(fs::exists(source)) << base;
    const std::string text = readScript(source);
    EXPECT_NE(text.find(" : Ph" + base), std::string::npos) << text;

    PhScriptModuleSource module;
    module.id = name;
    module.code = text;
    module.path = source.string();
    const PhScriptModuleResult result = domain->loadModule(module);
    // Not just "it compiled": a warning-free build is the point of the
    // template writing `protected override` instead of `public void`, which
    // the compiler reports as CS0114.
    ASSERT_TRUE(result.success) << base << ": " << result.diagnostic;
    EXPECT_EQ(result.diagnostic.find("CS0114"), std::string::npos)
        << base << ": " << result.diagnostic;
    ASSERT_EQ(result.classes.size(), 1u) << text;
    EXPECT_EQ(result.classes.front().baseTypeName, base) << text;

    // A member of each kind the base can have. The export is written *with
    // hints*, so the panel shows a 0..1 slider and the author can see where
    // that came from; a graph node also gets pins, which are a different thing
    // -- a value passing through rather than state the scene saves.
    const PhScriptProperty *speed =
        result.classes.front().findProperty("Speed");
    ASSERT_NE(speed, nullptr) << text;
    std::map<std::string, PhVariant> hints(speed->metadata.begin(),
                                           speed->metadata.end());
    EXPECT_DOUBLE_EQ(hints["min"].toDouble(), 0.0) << text;
    EXPECT_DOUBLE_EQ(hints["max"].toDouble(), 1.0) << text;
    EXPECT_EQ(hints["widget"].toString(), "slider") << text;

    // Pins for the whole graph-node family, not one name: an async node is a
    // node, and its script declares its pins the same way.
    PhTypeInfo *graphNode = PhTypeRegistry::findType("GraphNode");
    PhTypeInfo *baseType = PhTypeRegistry::findType(base);
    if (baseType && baseType->isDerivedFrom(graphNode)) {
      ASSERT_EQ(result.classes.front().ports.size(), 2u) << text;
      EXPECT_FALSE(result.classes.front().ports.front().output) << text;
      EXPECT_TRUE(result.classes.front().ports.back().output) << text;
    } else {
      EXPECT_TRUE(result.classes.front().ports.empty()) << text;
    }

    // And the hooks the base offers are the ones the class arrived with, so the
    // author's overrides are the methods that will actually run.
    for (const PhScriptHookInfo &hook : PhScriptType::hooksFor(base))
      EXPECT_TRUE(result.classes.front().hasMethod(hook.signature.name()))
          << base << " lost " << hook.signature.name() << ":\n"
          << text;

    // Named parameters, not arg0. The template reads them off the hook, and a
    // hook holding a copy of its signature taken before `.params(...)` ran had
    // none to give -- so every new script arrived saying `OnUpdate(double
    // arg0)` while the engine's own method called it deltaTime.
    if (text.find("void OnUpdate(") != std::string::npos)
      EXPECT_NE(text.find("void OnUpdate(double deltaTime)"), std::string::npos)
          << base << ":\n"
          << text;

    fs::remove(source);
    fs::remove(assetPath);
    domain->unloadModule(name);
  }
}

TEST_F(PhantomDotNetTest, CompilesAScriptAndDescribesItsClass) {
  const fs::path file = projectRoot / "assets" / "scripts" / "Spinner.cs";
  writeScript(file, kSpinner);

  PhScriptModuleSource source;
  source.id = "scripts/Spinner";
  source.code = kSpinner;
  source.path = file.string();

  const PhScriptModuleResult result = domain->loadModule(source);
  ASSERT_TRUE(result.success) << result.diagnostic;
  ASSERT_EQ(result.classes.size(), 1u);

  const PhScriptClass &declared = result.classes.front();
  EXPECT_EQ(declared.name, "Spinner");
  EXPECT_EQ(declared.baseTypeName, "Component3d");
  // The class has to land in the module of the file that declared it, which is
  // the mapping the debug information supplies.
  EXPECT_EQ(declared.moduleId, "scripts/Spinner");

  ASSERT_NE(declared.findProperty("Speed"), nullptr);
  ASSERT_NE(declared.findProperty("Label"), nullptr);
  EXPECT_EQ(declared.findProperty("Speed")->type,
            PhTypeRegistry::getType<double>());
  EXPECT_TRUE(declared.hasMethod("Advance"));

  // What the class declares the member starts as. Without it the property has
  // no value at all, and a value is what tells the editor which field to show.
  EXPECT_TRUE(declared.findProperty("Speed")->defaultValue.isValid());
  EXPECT_DOUBLE_EQ(declared.findProperty("Speed")->defaultValue.toDouble(),
                   2.5);
  EXPECT_EQ(declared.findProperty("Label")->defaultValue.toString(), "idle");
}

TEST_F(PhantomDotNetTest, ReportsCompilerErrorsAndKeepsThePreviousBuild) {
  const fs::path file = projectRoot / "assets" / "scripts" / "Spinner.cs";
  writeScript(file, kSpinner);

  PhScriptModuleSource source;
  source.id = "scripts/Spinner";
  source.code = kSpinner;
  source.path = file.string();
  ASSERT_TRUE(domain->loadModule(source).success);

  const fs::path broken = projectRoot / "assets" / "scripts" / "Broken.cs";
  writeScript(broken, "public class Broken : { this is not C# }");

  PhScriptModuleSource bad;
  bad.id = "scripts/Broken";
  bad.code = "public class Broken : { this is not C# }";
  bad.path = broken.string();

  const PhScriptModuleResult result = domain->loadModule(bad);
  EXPECT_FALSE(result.success);
  EXPECT_FALSE(result.diagnostic.empty());

  // The class that did compile is still there: a typo must not take a running
  // scene down with it.
  const auto classes = domain->classesOf("scripts/Spinner");
  ASSERT_EQ(classes.size(), 1u);
  EXPECT_EQ(classes.front().name, "Spinner");

  // Taking the bad script away is what puts the assembly back in a good state,
  // and it has to be enough on its own -- one broken file otherwise leaves
  // every later load reporting a failure that is no longer true.
  fs::remove(broken);
  domain->unloadModule("scripts/Broken");
  EXPECT_TRUE(domain->loadModule(source).success);
}

namespace {

int lineOf(const std::string &code, const std::string &needle) {
  const size_t at = code.find(needle);
  if (at == std::string::npos)
    return 0;
  return 1 +
         static_cast<int>(std::count(code.begin(), code.begin() + at, '\n'));
}

bool samePath(const std::string &a, const fs::path &b) {
  std::error_code ec;
  return !a.empty() &&
         fs::weakly_canonical(a, ec) == fs::weakly_canonical(b, ec);
}

// Keeps where each message said it came from.
class PlaceProbe : public PhLog::Sink {
public:
  struct Entry {
    std::string text;
    std::string file;
    int line = 0;
  };

  std::vector<Entry> entries() {
    std::lock_guard lock(_mutex);
    return _entries;
  }

  void write(const PhLog::Record &record) override {
    std::lock_guard lock(_mutex);
    _entries.push_back(
        {std::string(record.message), std::string(record.file), record.line});
  }

private:
  std::mutex _mutex;
  std::vector<Entry> _entries;
};

} // namespace

// Each compiler error is its own item at its own line, in the file the author
// edits -- not one block of MSBuild output belonging to no file.
TEST_F(PhantomDotNetTest, ACompileErrorNamesItsFileAndLine) {
  const fs::path file = projectRoot / "assets" / "scripts" / "Mistyped.cs";
  const std::string code = "using PhantomEngine.Scene3d;\n"
                           "\n"
                           "public class Mistyped : PhComponent3d\n"
                           "{\n"
                           "    public int Value() { return \"text\"; }\n"
                           "}\n";
  const int errorLine = lineOf(code, "return \"text\"");
  writeScript(file, code);

  PhScriptModuleSource source;
  source.id = "scripts/Mistyped";
  source.code = code;
  source.path = file.string();
  const PhScriptModuleResult loaded = domain->loadModule(source);
  // Gone before anything can fail: every script compiles together.
  fs::remove(file);
  domain->unloadModule(source.id);
  ASSERT_FALSE(loaded.success);

  const auto error = std::ranges::find_if(
      loaded.diagnostics, [](const auto &item) { return !item.warning; });
  ASSERT_NE(error, loaded.diagnostics.end()) << "no itemised error in:\n"
                                             << loaded.diagnostic;
  EXPECT_TRUE(samePath(error->file, file)) << error->file;
  EXPECT_EQ(error->line, errorLine);
  EXPECT_NE(error->message.find("CS0029"), std::string::npos) << error->message;
}

// An exception is logged at the line of the script that threw. It needs the
// assembly's symbols loaded with it; without them no frame knows a line.
TEST_F(PhantomDotNetTest, AThrowingHookIsLoggedAtItsLine) {
  auto sink = std::make_shared<PlaceProbe>();
  PhLog::addSink(sink);

  const fs::path file = projectRoot / "assets" / "scripts" / "Thrower.cs";
  const std::string code =
      "using System;\n"
      "using PhantomEngine.Scene3d;\n"
      "\n"
      "public class Thrower : PhComponent3d\n"
      "{\n"
      "    public void Explode()\n"
      "    {\n"
      "        throw new InvalidOperationException(\"boom\");\n"
      "    }\n"
      "}\n";
  const int throwLine = lineOf(code, "throw new");
  writeScript(file, code);

  PhScriptModuleSource source;
  source.id = "scripts/Thrower";
  source.code = code;
  source.path = file.string();
  ASSERT_TRUE(domain->loadModule(source).success);
  auto instance = domain->instantiate("Thrower", nullptr);
  ASSERT_NE(instance, nullptr);
  instance->call("Explode", {});

  const auto entries = sink->entries();
  const auto thrown = std::ranges::find_if(entries, [](const auto &entry) {
    return entry.text.find("boom") != std::string::npos;
  });
  ASSERT_NE(thrown, entries.end()) << "the exception was not logged";
  EXPECT_TRUE(samePath(thrown->file, file)) << thrown->file;
  EXPECT_EQ(thrown->line, throwLine);

  instance.reset();
  fs::remove(file);
  domain->unloadModule(source.id);
}

TEST_F(PhantomDotNetTest, InstantiatesAndReadsBackThroughTheBridge) {
  const fs::path file = projectRoot / "assets" / "scripts" / "Spinner.cs";
  writeScript(file, kSpinner);

  PhScriptModuleSource source;
  source.id = "scripts/Spinner";
  source.code = kSpinner;
  source.path = file.string();
  ASSERT_TRUE(domain->loadModule(source).success);

  auto instance = domain->instantiate("Spinner", nullptr);
  ASSERT_NE(instance, nullptr);

  EXPECT_TRUE(instance->hasMember("Speed"));
  EXPECT_FALSE(instance->hasMember("NoSuchMember"));
  EXPECT_DOUBLE_EQ(instance->get("Speed").toDouble(), 2.5);
  EXPECT_EQ(instance->get("Label").toString(), "idle");

  EXPECT_TRUE(instance->set("Speed", PhVariant(4.0)));
  EXPECT_DOUBLE_EQ(instance->get("Speed").toDouble(), 4.0);

  const PhVariant args[] = {PhVariant(0.5)};
  const PhVariant returned = instance->call("Advance", args);
  EXPECT_DOUBLE_EQ(returned.toDouble(), 4.5);
  EXPECT_DOUBLE_EQ(instance->get("Speed").toDouble(), 4.5);

  // A hook a script did not write is a normal thing to ask for.
  EXPECT_FALSE(instance->call("OnNothing", {}).isValid());
}

// Each scene's thread makes its own scripts: one lost to another made at the
// same moment answered every call with nothing.
TEST_F(PhantomDotNetTest, ScriptsMadeAtOnceFromManyThreadsAreAllThere) {
  const fs::path file = projectRoot / "assets" / "scripts" / "Spinner.cs";
  writeScript(file, kSpinner);
  PhScriptModuleSource source;
  source.id = "scripts/Spinner";
  source.code = kSpinner;
  source.path = file.string();
  ASSERT_TRUE(domain->loadModule(source).success);

  constexpr int kThreads = 8;
  constexpr int kEach = 50;
  std::vector<std::vector<std::shared_ptr<PhScriptInstance>>> made(kThreads);
  {
    std::vector<std::jthread> threads;
    for (int t = 0; t < kThreads; ++t)
      threads.emplace_back([&, t] {
        for (int i = 0; i < kEach; ++i) {
          auto instance = domain->instantiate("Spinner", nullptr);
          if (instance)
            instance->set("Speed", PhVariant(double(t * kEach + i)));
          made[t].push_back(std::move(instance));
        }
      });
  }
  for (int t = 0; t < kThreads; ++t)
    for (int i = 0; i < kEach; ++i) {
      ASSERT_NE(made[t][i], nullptr);
      EXPECT_DOUBLE_EQ(made[t][i]->get("Speed").toDouble(),
                       double(t * kEach + i))
          << "thread " << t << ", script " << i;
    }
}

TEST_F(PhantomDotNetTest, CarriesExportedStateAcrossAReload) {
  const fs::path file = projectRoot / "assets" / "scripts" / "Spinner.cs";
  writeScript(file, kSpinner);

  PhScriptModuleSource source;
  source.id = "scripts/Spinner";
  source.code = kSpinner;
  source.path = file.string();
  ASSERT_TRUE(domain->loadModule(source).success);

  auto before = domain->instantiate("Spinner", nullptr);
  ASSERT_NE(before, nullptr);
  ASSERT_TRUE(before->set("Speed", PhVariant(9.0)));
  ASSERT_TRUE(before->set("Label", PhVariant(std::string("running"))));
  const auto state = before->captureState();
  EXPECT_EQ(state.size(), 2u);

  auto after = domain->instantiate("Spinner", nullptr);
  ASSERT_NE(after, nullptr);
  after->restoreState(state);
  EXPECT_DOUBLE_EQ(after->get("Speed").toDouble(), 9.0);
  EXPECT_EQ(after->get("Label").toString(), "running");
}

TEST_F(PhantomDotNetTest, CompilesOffTheCallingThread) {
  // What a save costs the editor: the poll that notices it must not wait on a
  // compiler, and the change lands on the frame the build finishes.
  const auto codeWith = [](const char *value) {
    return std::string(R"(using PhantomEngine;
using PhantomEngine.Scene3d;

public class Deferred : PhComponent3d
{
    [Export] public double Value = )") +
           value + ";\n}\n";
  };
  const fs::path file = projectRoot / "assets" / "scripts" / "Deferred.cs";
  writeScript(file, codeWith("1.0"));

  PhScriptModuleSource source;
  source.id = "scripts/Deferred";
  source.code = codeWith("1.0");
  source.path = file.string();
  domain->stageModule(source);

  // ⚠️ A save, so not the domain's first build: that one also writes the
  // engine API it compiles against, on this thread and once -- with every
  // plugin loaded 75 files, a fifth of a second of disk on its own, which
  // timed the file system rather than whether the compiler ran here.
  ASSERT_TRUE(domain->prepareBuild(true));

  writeScript(file, codeWith("2.0"));
  source.code = codeWith("2.0");
  domain->stageModule(source);

  const auto started = std::chrono::steady_clock::now();
  const bool readyImmediately = domain->prepareBuild(false);
  const auto returned = std::chrono::steady_clock::now();
  EXPECT_FALSE(readyImmediately);

  // Generous, because this waits on a real compiler: what is being tested is
  // that the call above returned without waiting, not how fast MSBuild is on
  // whatever machine this runs on.
  for (int i = 0; i < 6000 && !domain->prepareBuild(false); ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(10));

  ASSERT_TRUE(domain->prepareBuild(false));
  // Next to the build itself, which a busy machine slows down as well: had the
  // call waited for it, nothing would have been left to wait for.
  const auto milliseconds = [](auto time) {
    return std::chrono::duration_cast<std::chrono::milliseconds>(time);
  };
  EXPECT_LT(milliseconds(returned - started),
            milliseconds(std::chrono::steady_clock::now() - returned));
  const auto classes = domain->classesOf("scripts/Deferred");
  ASSERT_EQ(classes.size(), 1u);
  EXPECT_EQ(classes.front().name, "Deferred");

  // Unchanged text costs nothing: merely looking at a script must not compile.
  domain->stageModule(source);
  EXPECT_TRUE(domain->prepareBuild(false));

  fs::remove(file);
  domain->unloadModule("scripts/Deferred");
}

// Phase 7's whole point: a C# class has to arrive in the engine exactly as a
// Python one does. Every other test here talks to the domain directly, which
// skips the layer that turns a described class into a reflected type.
TEST_F(PhantomDotNetTest, RegistersACSharpClassAsAReflectedType) {
  const fs::path file = projectRoot / "assets" / "scripts" / "Spinner.cs";
  writeScript(file, kSpinner);

  PhScriptModuleSource source;
  source.id = "scripts/Spinner";
  source.code = kSpinner;
  source.path = file.string();

  const PhScriptModuleResult result = scripting->loadModule("csharp", source);
  ASSERT_TRUE(result.success) << result.diagnostic;

  PhTypeInfo *type = PhTypeRegistry::findType("Spinner");
  ASSERT_NE(type, nullptr) << "the class never became a reflected type";

  // The base the script named, which is also what an object of the class is:
  // there is no separate class for a component that carries a script.
  PhTypeInfo *base = PhTypeRegistry::findType("Component3d");
  ASSERT_NE(base, nullptr);
  EXPECT_TRUE(type->isDerivedFrom(base));

  // The exported members are what the property panel and serialization see.
  EXPECT_NE(type->findProperty("Speed"), nullptr);
  EXPECT_NE(type->findProperty("Label"), nullptr);
}

// What the assembly was built from, recorded beside it. The next launch reads
// this to tell that the file already on disk is still the answer, instead of
// spending MSBuild's startup to arrive at it again -- and it is a file list,
// not just timestamps, because a deleted script has to invalidate the build
// and its absence changes no timestamp.
TEST_F(PhantomDotNetTest, ABuildRecordsWhatItWasBuiltFrom) {
  const fs::path file = projectRoot / "assets" / "scripts" / "Recorded.cs";
  writeScript(file, R"(using PhantomEngine;
using PhantomEngine.Scene3d;

public class Recorded : PhComponent3d
{
    [Export] public double Speed = 1.0;
}
)");

  PhScriptModuleSource source;
  source.id = "scripts/Recorded";
  source.code = "the file on disk is what compiles";
  source.path = file.string();
  ASSERT_TRUE(domain->loadModule(source).success);

  const fs::path manifest =
      projectRoot / ".phantom" / "csharp" / "bin" / "PhantomScripts.inputs";
  ASSERT_TRUE(fs::exists(manifest));
  std::ifstream recorded(manifest);
  const std::string listed((std::istreambuf_iterator<char>(recorded)),
                           std::istreambuf_iterator<char>());
  EXPECT_NE(listed.find("Recorded.cs"), std::string::npos) << listed;
  EXPECT_NE(listed.find("PhantomScripts.csproj"), std::string::npos) << listed;

  fs::remove(file);
}

TEST_F(PhantomDotNetTest, LetsOneScriptReferenceAnother) {
  // The point of compiling the whole asset tree as one assembly: a script names
  // a type from another script without anyone maintaining a project file.
  writeScript(projectRoot / "assets" / "scripts" / "Shared.cs",
              "namespace Scripts { public static class Shared "
              "{ public static double Gain => 3.0; } }\n");

  const char *user = R"(using PhantomEngine;
using PhantomEngine.Scene3d;
using Scripts;

public class Amplifier : PhComponent3d
{
    [Export] public double Level = Shared.Gain;
}
)";
  const fs::path file = projectRoot / "assets" / "scripts" / "Amplifier.cs";
  writeScript(file, user);

  PhScriptModuleSource source;
  source.id = "scripts/Amplifier";
  source.code = user;
  source.path = file.string();

  const PhScriptModuleResult result = domain->loadModule(source);
  ASSERT_TRUE(result.success) << result.diagnostic;
  ASSERT_EQ(result.classes.size(), 1u);
  EXPECT_EQ(result.classes.front().name, "Amplifier");

  auto instance = domain->instantiate("Amplifier", nullptr);
  ASSERT_NE(instance, nullptr);
  EXPECT_DOUBLE_EQ(instance->get("Level").toDouble(), 3.0);
}

// The path the editor actually takes, and the one every other test here skips:
// a script *asset*, described through the server. The server keys an
// asset-backed module as "asset:<id>", so a backend that named its modules
// after file paths would answer with classes filed under a name nobody asks
// for -- and the class list would come back empty.
TEST_F(PhantomDotNetTest, DescribesAScriptAssetUnderTheServersModuleId) {
  auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  ASSERT_NE(assets, nullptr);

  const fs::path assetPath = projectRoot / "assets" / "Rotator.asset";
  ASSERT_TRUE(assets->createAsset("ScriptResource", assetPath.string(), ".cs"));

  auto script = std::dynamic_pointer_cast<PhScriptResource>(
      assets->openAsset(assetPath.string()));
  ASSERT_NE(script, nullptr);
  EXPECT_EQ(script->language(), "csharp");

  const auto classes = scripting->classesOfScript(script);
  ASSERT_EQ(classes.size(), 1u) << "the asset's class was not found";
  EXPECT_EQ(classes.front().name, "Rotator");
  EXPECT_EQ(classes.front().moduleId, "asset:" + script->id());

  // And that class is a type the editor can put on a node.
  PhTypeInfo *type = PhTypeRegistry::findType("Rotator");
  ASSERT_NE(type, nullptr);
  EXPECT_GT(type->constructorCount(), 0u);

  scripting->unloadModule("csharp", "asset:" + script->id());
  fs::remove(assetPath);
  fs::remove(projectRoot / "assets" / "Rotator.cs");
}

// A class extending a node kind declares pins, and they are not exports: an
// export is the object's own state and is saved with the scene, a pin is where
// a value passes through. The node grows the pins the class declared, and what
// Process() left on an output member is on the pin when it returns.
TEST_F(PhantomDotNetTest,
       AGraphNodeScriptDeclaresPinsAndMovesValuesThroughThem) {
  const char *code = R"(using PhantomEngine;
using PhantomEngine.Graph;

public class Suffix : PhGraphNode
{
    [Input] public string Text = "";
    [Output] public string Out = "";
    [Export] public string Tail = "-done";

    protected override void Process()
    {
        Out = Text + Tail;
    }
}
)";
  auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  ASSERT_NE(assets, nullptr);

  // Asset-backed, because that is what a node built from nothing but a class
  // name resolves against: the module id says which asset holds the code.
  const fs::path assetPath = projectRoot / "assets" / "Suffix.asset";
  ASSERT_TRUE(assets->createAsset("ScriptResource", assetPath.string(), ".cs"));
  auto script = std::dynamic_pointer_cast<PhScriptResource>(
      assets->openAsset(assetPath.string()));
  ASSERT_NE(script, nullptr);
  script->setText(code);

  const fs::path file = projectRoot / "assets" / "Suffix.cs";
  writeScript(file, code);

  PhScriptModuleSource source;
  source.id = "asset:" + script->id();
  source.code = code;
  source.path = file.string();

  // Through the server: this is where a described class becomes a type in the
  // registry, which is what a node bound by class name resolves against.
  const PhScriptModuleResult result = scripting->loadModule("csharp", source);
  ASSERT_TRUE(result.success) << result.diagnostic;
  ASSERT_EQ(result.classes.size(), 1u);

  const PhScriptClass &cls = result.classes.front();
  ASSERT_EQ(cls.ports.size(), 2u);
  EXPECT_EQ(cls.ports[0].name, "Text");
  EXPECT_FALSE(cls.ports[0].output);
  EXPECT_TRUE(cls.ports[1].output);
  // The pin is not among the properties, and the export is not among the pins.
  EXPECT_EQ(cls.properties.size(), 1u);
  EXPECT_EQ(cls.properties.front().name, "Tail");

  // Built from the type name, the way the graph's create-node does it.
  PhTypeInfo *type = PhTypeRegistry::findType("Suffix");
  ASSERT_NE(type, nullptr);
  PhCreateResult made = type->tryCreate();
  ASSERT_TRUE(made.success) << made.diagnostic;
  auto *node = static_cast<PhGraphNode *>(made.value.objectRef().get());
  ASSERT_NE(node, nullptr);
  EXPECT_EQ(node->typeName(), "Suffix");

  ASSERT_NE(node->findInput("Text"), nullptr);
  ASSERT_NE(node->findOutput("Out"), nullptr);
  EXPECT_EQ(node->findInput("Text")->dataType(), "string");
  EXPECT_EQ(node->portCount(), 2u);

  ASSERT_TRUE(PhScriptHost::ensure(*node).attachScript())
      << PhScriptHost::ensure(*node).scriptDiagnostic();
  node->findInput("Text")->setValue(std::string("go"));
  node->process();
  EXPECT_EQ(node->findOutput("Out")->value().toString(), "go-done");

  scripting->unloadModule("csharp", source.id);
  fs::remove(assetPath);
  fs::remove(file);
}

// Slow work from C#, off the graph thread. The managed side is called from a
// std::async worker here, which is the part worth proving: a runtime that is
// only ever entered from the thread that started it would fault instead.
TEST_F(PhantomDotNetTest, AScriptCanDoItsWorkOffTheGraphThread) {
  const char *code = R"(using System.Threading;
using PhantomEngine;
using PhantomEngine.Graph;

public class SlowCs : PhAsyncGraphNode
{
    [Input] public string Text = "";
    [Output] public string Out = "";
    [Output] public string ThreadName = "";

    protected override bool PrepareJob()
    {
        return Text != "";
    }

    protected override void RunJob()
    {
        Thread.Sleep(50);
        Out = Text + "-slow";
        ThreadName = Thread.CurrentThread.ManagedThreadId.ToString();
    }
}
)";
  const fs::path file = projectRoot / "assets" / "scripts" / "SlowCs.cs";
  writeScript(file, code);

  PhScriptModuleSource source;
  source.id = "scripts/SlowCs";
  source.code = code;
  source.path = file.string();

  const PhScriptModuleResult result = domain->loadModule(source);
  ASSERT_TRUE(result.success) << result.diagnostic;
  ASSERT_EQ(result.classes.size(), 1u);
  EXPECT_EQ(result.classes.front().baseTypeName, "AsyncGraphNode");
  EXPECT_EQ(result.classes.front().ports.size(), 3u);

  fs::remove(file);
}

// Exec pins from C#: the same thing the Python side does, in the language that
// declares them with attributes and a marker type.
TEST_F(PhantomDotNetTest, ExecPinsWorkFromCSharp) {
  const char *code = R"(using PhantomEngine;
using PhantomEngine.Graph;

public class Pulser : PhGraphNode
{
    [Input] public PhExec Go;
    [Input] public string Text = "";
    [Output] public string Out = "";
    [Output] public PhExec Done;

    protected override void Process()
    {
        Out = Text + "-pulsed";
        Trigger("Done");
    }
}
)";
  const fs::path file = projectRoot / "assets" / "scripts" / "Pulser.cs";
  writeScript(file, code);

  PhScriptModuleSource source;
  source.id = "scripts/Pulser";
  source.code = code;
  source.path = file.string();

  const PhScriptModuleResult result = domain->loadModule(source);
  ASSERT_TRUE(result.success) << result.diagnostic;
  ASSERT_EQ(result.classes.size(), 1u);

  const PhScriptClass &cls = result.classes.front();
  ASSERT_EQ(cls.ports.size(), 4u);
  const PhScriptPort *go = cls.findPort("Go");
  const PhScriptPort *done = cls.findPort("Done");
  ASSERT_NE(go, nullptr);
  ASSERT_NE(done, nullptr);
  EXPECT_TRUE(go->exec) << "Exec was not recognised as an exec pin";
  EXPECT_FALSE(go->output);
  EXPECT_TRUE(done->exec);
  EXPECT_TRUE(done->output);

  fs::remove(file);
}

// The same editor hints from C#, where they are attribute arguments -- pure
// metadata, so reading them needs no code to run.
TEST_F(PhantomDotNetTest, ExportedMembersCarryEditorHints) {
  const char *code = R"(using PhantomEngine;
using PhantomEngine.Scene3d;

public class Hinted : PhComponent3d
{
    [Export(Min = 0.0, Max = 180.0, Widget = "slider", Decimals = 1)]
    public double Speed = 90.0;

    [Export] public double Plain = 1.0;
}
)";
  const fs::path file = projectRoot / "assets" / "scripts" / "Hinted.cs";
  writeScript(file, code);

  PhScriptModuleSource source;
  source.id = "scripts/Hinted";
  source.code = code;
  source.path = file.string();

  const PhScriptModuleResult result = domain->loadModule(source);
  ASSERT_TRUE(result.success) << result.diagnostic;
  ASSERT_EQ(result.classes.size(), 1u);

  const PhScriptProperty *speed = result.classes.front().findProperty("Speed");
  ASSERT_NE(speed, nullptr);
  EXPECT_DOUBLE_EQ(speed->defaultValue.toDouble(), 90.0);

  std::map<std::string, PhVariant> hints(speed->metadata.begin(),
                                         speed->metadata.end());
  EXPECT_DOUBLE_EQ(hints["min"].toDouble(), 0.0);
  EXPECT_DOUBLE_EQ(hints["max"].toDouble(), 180.0);
  EXPECT_EQ(hints["widget"].toString(), "slider");
  EXPECT_EQ(hints["decimals"].toInteger(), 1);

  // A bare [Export] asks for nothing, so the panel's own defaults stand.
  const PhScriptProperty *plain = result.classes.front().findProperty("Plain");
  ASSERT_NE(plain, nullptr);
  EXPECT_TRUE(plain->metadata.empty());

  fs::remove(file);
  domain->unloadModule("scripts/Hinted");
}

// One file that does not compile takes the whole assembly with it, because the
// asset tree builds as one. That is the same bargain Unity makes, but it has to
// be *said*: an empty class list otherwise looks exactly like a script that
// declares nothing, and the author has no way to tell a typo from a decision.
TEST_F(PhantomDotNetTest, ABrokenScriptIsReportedRatherThanSilentlyEmpty) {
  auto *assets = PhEngine::instance().findSubsystem<PhAssetServer>();
  ASSERT_NE(assets, nullptr);

  const fs::path assetPath = projectRoot / "assets" / "Typo.asset";
  ASSERT_TRUE(assets->createAsset("ScriptResource", assetPath.string(), ".cs"));
  const fs::path source = projectRoot / "assets" / "Typo.cs";

  // "oerride" -- the kind of thing that actually happens.
  writeScript(source, "using PhantomEngine;\n"
                      "using PhantomEngine.Scene3d;\n"
                      "\n"
                      "public class Typo : PhComponent3d\n"
                      "{\n"
                      "    public oerride void OnStart() { }\n"
                      "}\n");

  auto script = std::dynamic_pointer_cast<PhScriptResource>(
      assets->openAsset(assetPath.string()));
  ASSERT_NE(script, nullptr);
  script->reload();

  EXPECT_TRUE(scripting->classesOfScript(script).empty());

  const std::string diagnostic = scripting->scriptDiagnostic(script);
  EXPECT_FALSE(diagnostic.empty()) << "the compiler's complaint was swallowed";
  // The compiler's own words, naming the file and what it objected to.
  EXPECT_NE(diagnostic.find("Typo.cs"), std::string::npos) << diagnostic;
  EXPECT_NE(diagnostic.find("error CS1519"), std::string::npos) << diagnostic;

  // And nothing else. The tool repeats every error in a summary and then adds
  // its own tally and elapsed time; a reader looking for what to fix should not
  // have to sort that out. One error, one line.
  EXPECT_EQ(std::ranges::count(diagnostic, '\n'), 1) << diagnostic;
  // The project path is the same for every error and only crowds the line.
  EXPECT_EQ(diagnostic.find("PhantomScripts.csproj"), std::string::npos)
      << diagnostic;

  fs::remove(source);
  fs::remove(assetPath);
  scripting->unloadModule("csharp", "asset:" + script->id());
}

// The engine names its hooks on_start / on_update; C# writes OnStart /
// OnUpdate. Both have to arrive, and a script that declares them without
// `override` -- which is what anyone writes first -- has to work too.
TEST_F(PhantomDotNetTest, LifecycleHooksReachAScriptWrittenTheCSharpWay) {
  const char *code = R"(using PhantomEngine;
using PhantomEngine.Scene3d;

public class Ticker : PhComponent3d
{
    [Export] public double Started = 0.0;
    [Export] public double Ticks = 0.0;
    [Export] public double LastDelta = 0.0;

    public void OnStart()
    {
        Started = 1.0;
    }

    public void OnUpdate(double delta)
    {
        Ticks += 1.0;
        LastDelta = delta;
    }
}
)";
  const fs::path file = projectRoot / "assets" / "scripts" / "Ticker.cs";
  writeScript(file, code);

  PhScriptModuleSource source;
  source.id = "scripts/Ticker";
  source.code = code;
  source.path = file.string();
  ASSERT_TRUE(domain->loadModule(source).success);

  auto instance = domain->instantiate("Ticker", nullptr);
  ASSERT_NE(instance, nullptr);

  // The host asks by the engine's name, and only calls what answers.
  EXPECT_TRUE(instance->hasMember("on_start"));
  EXPECT_TRUE(instance->hasMember("on_update"))
      << "the update hook was never found";

  instance->call("on_start", {});
  EXPECT_DOUBLE_EQ(instance->get("Started").toDouble(), 1.0);

  const PhVariant args[] = {PhVariant(0.25)};
  instance->call("on_update", args);
  instance->call("on_update", args);
  EXPECT_DOUBLE_EQ(instance->get("Ticks").toDouble(), 2.0)
      << "the update hook was found but never ran";
  EXPECT_DOUBLE_EQ(instance->get("LastDelta").toDouble(), 0.25);

  fs::remove(file);
  domain->unloadModule("scripts/Ticker");
}

// Rebuilding replaces the assembly, and the load context that held every live
// object goes with it. An object that was running has to notice: a call that
// quietly does nothing looks exactly like a script whose hook is empty.
TEST_F(PhantomDotNetTest, ARebuildDoesNotLeaveLiveObjectsSilentlyDead) {
  const char *code = R"(using PhantomEngine;
using PhantomEngine.Scene3d;

public class Counter : PhComponent3d
{
    [Export] public double Ticks = 0.0;

    public void OnUpdate(double delta)
    {
        Ticks += 1.0;
    }
}
)";
  const fs::path file = projectRoot / "assets" / "scripts" / "Counter.cs";
  writeScript(file, code);

  // Through the server, which is the path the editor takes -- and the only one
  // that can queue the rebuild.
  PhScriptModuleSource source;
  source.id = "scripts/Counter";
  source.code = code;
  source.path = file.string();
  ASSERT_TRUE(scripting->loadModule("csharp", source).success);

  auto instance = domain->instantiate("Counter", nullptr);
  ASSERT_NE(instance, nullptr);
  const PhVariant args[] = {PhVariant(0.5)};
  instance->call("on_update", args);
  ASSERT_DOUBLE_EQ(instance->get("Ticks").toDouble(), 1.0);

  // Something else in the project changes, which rebuilds the whole assembly.
  const fs::path other = projectRoot / "assets" / "scripts" / "Bystander.cs";
  writeScript(other, "using PhantomEngine;\n"
                     "using PhantomEngine.Scene3d;\n"
                     "\n"
                     "public class Bystander : PhComponent3d\n"
                     "{\n"
                     "    [Export] public double Unused = 0.0;\n"
                     "}\n");
  PhScriptModuleSource bystander;
  bystander.id = "scripts/Bystander";
  bystander.code = "unused";
  bystander.path = other.string();
  ASSERT_TRUE(scripting->loadModule("csharp", bystander).success);

  // The object from before the rebuild: whatever it does now, it must not
  // pretend to still be running.
  instance->call("on_update", args);
  EXPECT_FALSE(instance->hasMember("on_update"))
      << "a dead object still claims to have its hooks";

  // And the engine has to be told, or a scripted object in a running scene
  // would simply stop -- its update called every frame and doing nothing.
  // Queuing is how the rebuild reaches the thread that owns each object.
  EXPECT_GT(scripting->processReloads(), 0u)
      << "nothing was queued to rebuild after the assembly was replaced";

  fs::remove(file);
  fs::remove(other);
  scripting->unloadModule("csharp", "scripts/Counter");
  scripting->unloadModule("csharp", "scripts/Bystander");
}

// The language-server setting arrives with the plugin, and is found by what it
// says it serves rather than by its name -- so the editor honours it without
// knowing this type exists, and a build without the plugin shows no dead field
// for a language it cannot run.
TEST_F(PhantomDotNetTest, ContributesItsOwnLanguageServerSetting) {
  auto *settings = PhEngine::instance().findSubsystem<PhSettingsServer>();
  ASSERT_NE(settings, nullptr);

  PhTypeInfo *type = PhTypeRegistry::findType("CSharpEditorSettings");
  ASSERT_NE(type, nullptr) << "the plugin's settings type is not registered";
  EXPECT_NE(settings->findSection(type), nullptr)
      << "the section was never discovered after the plugin loaded";

  // Personal and GUI-only: a headless build never opens a language server, and
  // which tools are installed differs per machine.
  EXPECT_EQ(PhSettingsServer::domainOf(type), PhSettingsDomain::Editor);
  EXPECT_EQ(PhSettingsServer::scopeOf(type), PhSettingsScope::User);

  const PhPropertyInfo *command = type->findProperty("languageServer");
  ASSERT_NE(command, nullptr);
  EXPECT_EQ(command->meta(PhMeta::ScriptLanguageServer), "csharp");
}

// The C# half of the same thing: a script names the module its base comes from,
// mirroring `from PhantomEngine.Scene3d import Component3d`.
TEST_F(PhantomDotNetTest, TypesAreReachableThroughTheirModuleNamespace) {
  const char *code = R"(using PhantomEngine;
using PhantomEngine.Core;
using PhantomEngine.Scene3d;

public class Qualified : PhComponent3d
{
    [Export] public double Speed = 1.0;

    public PhObject? Owner => Node;
}
)";
  const fs::path file = projectRoot / "assets" / "scripts" / "Qualified.cs";
  writeScript(file, code);

  PhScriptModuleSource source;
  source.id = "scripts/Qualified";
  source.code = code;
  source.path = file.string();

  const PhScriptModuleResult result = domain->loadModule(source);
  ASSERT_TRUE(result.success) << result.diagnostic;
  ASSERT_EQ(result.classes.size(), 1u);
  EXPECT_EQ(result.classes.front().name, "Qualified");
  EXPECT_EQ(result.classes.front().baseTypeName, "Component3d");

  // Every one of those lines is load-bearing, including the root: the project
  // declares no global using of ours, so nothing is in scope that the file does
  // not say. Otherwise a line a person writes gets reported as unnecessary,
  // which reads as the line being wrong.
  //
  // Checked by taking each away and seeing the name it brings in go with it,
  // and for that reason and not another -- a compile can fail for anything, and
  // a test that only asks whether it failed would pass on the wrong error.
  for (const auto &[line, name] :
       {std::pair{"using PhantomEngine;\n", "Export"},
        std::pair{"using PhantomEngine.Core;\n", "PhObject"}}) {
    std::string without = code;
    without.erase(without.find(line), std::string(line).size());
    writeScript(file, without);
    source.code = without;
    const PhScriptModuleResult missing = domain->loadModule(source);
    EXPECT_FALSE(missing.success)
        << name << " resolved without the using that brings it in";
    EXPECT_NE(missing.diagnostic.find(name), std::string::npos)
        << missing.diagnostic;
  }

  fs::remove(file);
  domain->unloadModule("scripts/Qualified");
}

// ===========================================================================
// The generated engine API
// ===========================================================================
//
// Python's binding builds real classes at import time and its .pyi only
// describes them. The .NET bridge builds nothing, so the equivalent has to be
// generated as code: without it a script has `node["position"]` and no symbol
// for an editor to complete, which is exactly what it had.

TEST_F(PhantomDotNetTest, GeneratesATypedClassForEveryReflectedType) {
  const std::string scene3d =
      PhScriptStubGenerator::generateCSharpModule("Scene3d");

  EXPECT_NE(scene3d.find("namespace PhantomEngine.Scene3d;"),
            std::string::npos);
  // A reference property keeps its type, which is what makes the API worth
  // having: untyped, everything reached through one would be untyped too.
  EXPECT_NE(scene3d.find("global::PhantomEngine.Math.PhVector3f? Position"),
            std::string::npos)
      << "Node3d.Position is not typed";
  // The engine's own spelling travels in the call; C#'s is what a script reads.
  EXPECT_NE(scene3d.find("Get(\"position\")"), std::string::npos);
  // Enums come across as their own type rather than a bare integer.
  EXPECT_NE(scene3d.find("public enum PhPhysicsJointType : long"),
            std::string::npos);

  // A plugin's types are in it too: the API is generated per project, after the
  // plugins are loaded, which is the whole reason it is not shipped prebuilt.
  if (PhTypeRegistry::findType("MujocoPhysicsProvider"))
    EXPECT_FALSE(PhScriptStubGenerator::generateCSharpModule("Mujoco").empty());
}

// Reflection drops the vendor prefix; C# puts it back. A `using` line drops a
// whole module's names into a file's scope, where a flat Object, Image or Timer
// meets System's, another module's, and the script's own -- so the prefix is a
// rule here rather than a list of the names that happen to collide.
TEST_F(PhantomDotNetTest, EveryGeneratedTypeCarriesTheVendorPrefix) {
  const std::string math = PhScriptStubGenerator::generateCSharpModule("Math");
  EXPECT_NE(math.find("public class PhVector3f "), std::string::npos);
  EXPECT_EQ(math.find("public class Vector3f "), std::string::npos);

  // Only on this side. The engine's own name travels with the class, and
  // everything the bridge looks up is keyed by that one.
  EXPECT_NE(math.find("EngineType(\"Vector3f\")"), std::string::npos);

  const std::string core = PhScriptStubGenerator::generateCSharpModule("Core");
  EXPECT_EQ(core.find("public class PhObject "), std::string::npos)
      << "the root is hand-written; generating it would collide";
}

// The one that matters: a script written against the generated API compiles,
// runs, and moves real values in and out of a real engine object.
TEST_F(PhantomDotNetTest, AScriptReachesTheEngineThroughTheGeneratedApi) {
  const char *code = R"(using PhantomEngine;
using PhantomEngine.Scene3d;

public class Mover : PhComponent3d
{
    [Export] public double Reported = 0.0;

    public double ReadX(PhNode3d node) => node.Position?.X ?? -1.0;

    public void MoveTo(PhNode3d node, double x)
    {
        var position = node.Position;
        if (position is not null)
        {
            position.X = x;
            node.Position = position;
        }
    }

    public string NameOf(PhNode3d node) => node.Name;
}
)";
  const fs::path file = projectRoot / "assets" / "scripts" / "Mover.cs";
  writeScript(file, code);

  PhScriptModuleSource source;
  source.id = "scripts/Mover";
  source.code = code;
  source.path = file.string();
  const PhScriptModuleResult result = domain->loadModule(source);
  ASSERT_TRUE(result.success) << result.diagnostic;

  PhScene3d scene;
  auto *node = scene.createNode("Target");
  ASSERT_NE(node, nullptr);
  node->transform().setPosition(PhVector3f(3.0f, 0.0f, 0.0f));

  auto instance = domain->instantiate("Mover", nullptr);
  ASSERT_NE(instance, nullptr);

  // Reading a by-value property: the engine copies it for the call, so the
  // handle the script gets would dangle unless the copy came with it.
  const PhVariant args[] = {PhVariant(static_cast<PhObject *>(node))};
  EXPECT_EQ(instance->call("NameOf", args).toString(), "Target");
  EXPECT_DOUBLE_EQ(instance->call("ReadX", args).toDouble(), 3.0);

  // ...and writing one back, which needs the type to travel with the handle or
  // the engine would read a Vector3f as a PhObject.
  const PhVariant moveArgs[] = {PhVariant(static_cast<PhObject *>(node)),
                                PhVariant(7.5)};
  instance->call("MoveTo", moveArgs);
  EXPECT_FLOAT_EQ(node->transform().position().x(), 7.5f);

  fs::remove(file);
  domain->unloadModule("scripts/Mover");
}

// `new PhVector2f()` has to produce a real engine value, not an empty wrapper.
//
// An empty one is the worst kind of wrong: it accepts every write and answers
// every read with the type's zero, so a script that sets a field and reads it
// back sees 0 with nothing to suggest why.
TEST_F(PhantomDotNetTest, AValueTypeCanBeConstructedAndKeepsWhatIsWrittenToIt) {
  const char *code = R"(using PhantomEngine;
using PhantomEngine.Math;
using PhantomEngine.Scene3d;

public class Holder : PhComponent3d
{
    private PhVector2f _vec = new PhVector2f();
    private PhVector2f _made = new PhVector2f(1.0, 2.0);

    public double Roundtrip(double x)
    {
        _vec.X = x;
        return _vec.X;
    }

    public double MadeY() => _made.Y;
}
)";
  const fs::path file = projectRoot / "assets" / "scripts" / "Holder.cs";
  writeScript(file, code);

  PhScriptModuleSource source;
  source.id = "scripts/Holder";
  source.code = code;
  source.path = file.string();
  const PhScriptModuleResult loaded = domain->loadModule(source);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;

  auto instance = domain->instantiate("Holder", nullptr);
  ASSERT_NE(instance, nullptr);

  // Float, not double: PhVector2f holds floats, and the boundary carrying
  // doubles does not change what the engine stores.
  const PhVariant args[] = {PhVariant(4.3)};
  EXPECT_FLOAT_EQ(
      static_cast<float>(instance->call("Roundtrip", args).toDouble()), 4.3f);

  // The type's own constructors come across too, so a value can be built the
  // way C# expects rather than made empty and filled field by field.
  EXPECT_DOUBLE_EQ(instance->call("MadeY", {}).toDouble(), 2.0);

  fs::remove(file);
  domain->unloadModule("scripts/Holder");
}

// ...and the shape that cannot be made honest is not offered at all. A mesh
// component belongs to a node; `new PhMeshComponent3d()` could only ever wrap
// nothing.
TEST_F(PhantomDotNetTest, AnEngineObjectIsNotConstructibleFromAScript) {
  const std::string scene3d =
      PhScriptStubGenerator::generateCSharpModule("Scene3d");
  EXPECT_EQ(scene3d.find("public PhMeshComponent3d() "), std::string::npos);
  // The bases a script extends keep theirs: the host sets the handle right
  // after building one. Which types those are is not a fact about nodes versus
  // components -- Node3d is one too -- but about what said `.scriptable()`.
  EXPECT_NE(scene3d.find("public PhComponent3d() { }"), std::string::npos);
  EXPECT_NE(scene3d.find("public PhNode3d() { }"), std::string::npos);

  // A value builds one, and does so through a type of its own rather than a
  // bare string: with a constructor of the value's that takes a string, the two
  // forms would otherwise be the same signature.
  const std::string math = PhScriptStubGenerator::generateCSharpModule("Math");
  EXPECT_NE(
      math.find("public PhVector2f() : base(new "
                "global::PhantomEngine.DotNet.EngineTypeName(\"Vector2f\"))"),
      std::string::npos);
  // ...including the ones it actually declares.
  EXPECT_NE(math.find("public PhVector3f(double x, double y, double z)"),
            std::string::npos);
}

// An exported engine value is a property like any other: the panel has to see
// its type, its declared value, and be able to write it back.
//
// Everything downstream -- the editor field, serialization, undo, the AI tools
// -- works from the reflected type, so getting that right is the whole job.
TEST_F(PhantomDotNetTest, AnExportedEngineValueIsAReflectedProperty) {
  const char *code = R"(using PhantomEngine;
using PhantomEngine.Math;
using PhantomEngine.Scene3d;

public class Placed : PhComponent3d
{
    [Export] public PhVector2f Offset = new PhVector2f(1.0, 2.0);
}
)";
  const fs::path file = projectRoot / "assets" / "scripts" / "Placed.cs";
  writeScript(file, code);

  PhScriptModuleSource source;
  source.id = "scripts/Placed";
  source.code = code;
  source.path = file.string();
  const PhScriptModuleResult loaded = domain->loadModule(source);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;
  ASSERT_EQ(loaded.classes.size(), 1u);

  const auto &properties = loaded.classes.front().properties;
  const auto offset =
      std::ranges::find(properties, "Offset", &PhScriptProperty::name);
  ASSERT_NE(offset, properties.end()) << "the exported value was not described";

  // The engine's own type, so the panel draws the field it draws for a native
  // PhVector2f rather than a line of text.
  ASSERT_NE(offset->type, nullptr);
  EXPECT_EQ(offset->type->name(), "Vector2f");

  // ...and what the class says it starts as, which JSON could not have
  // carried: it is a handle to something the engine owns.
  ASSERT_TRUE(offset->defaultValue.isValid());
  PhTypeInfo *vector = PhTypeRegistry::findType("Vector2f");
  ASSERT_NE(vector, nullptr);
  void *value = offset->defaultValue.objectRef().get();
  ASSERT_NE(value, nullptr);
  EXPECT_FLOAT_EQ(
      static_cast<float>(vector->getPropertyValue(value, "x").toDouble()),
      1.0f);
  EXPECT_FLOAT_EQ(
      static_cast<float>(vector->getPropertyValue(value, "y").toDouble()),
      2.0f);

  fs::remove(file);
  domain->unloadModule("scripts/Placed");
}

// The same exported value, read while the script is running.
//
// A running object answers for itself, and what it answered with was a pointer
// into its own field -- good only for the length of the call. The panel puts
// what it reads into a snapshot that outlives the call and crosses threads, so
// it has to be a value, not a reference.
TEST_F(PhantomDotNetTest, AnExportedEngineValueSurvivesLeavingTheScript) {
  const char *code = R"(using PhantomEngine;
using PhantomEngine.Math;
using PhantomEngine.Scene3d;

public class Running : PhComponent3d
{
    [Export] public PhVector2f Offset = new PhVector2f(3.0, 4.0);
}
)";
  const fs::path file = projectRoot / "assets" / "scripts" / "Running.cs";
  writeScript(file, code);

  PhScriptModuleSource source;
  source.id = "scripts/Running";
  source.code = code;
  source.path = file.string();
  ASSERT_TRUE(domain->loadModule(source).success);

  auto instance = domain->instantiate("Running", nullptr);
  ASSERT_NE(instance, nullptr);

  const PhVariant read = instance->get("Offset");
  ASSERT_TRUE(read.isValid());
  // Owned, so it can be put somewhere and read later. A reference would have
  // no shared holder at all, and the panel's converters key off that.
  auto held = read.objectRef();
  ASSERT_NE(held, nullptr) << "the value came back as a reference";

  PhTypeInfo *vector = PhTypeRegistry::findType("Vector2f");
  ASSERT_NE(vector, nullptr);
  EXPECT_FLOAT_EQ(
      static_cast<float>(vector->getPropertyValue(held.get(), "x").toDouble()),
      3.0f);
  EXPECT_FLOAT_EQ(
      static_cast<float>(vector->getPropertyValue(held.get(), "y").toDouble()),
      4.0f);

  fs::remove(file);
  domain->unloadModule("scripts/Running");
}

// An exported member typed as one of the engine's objects. It is a *reference*,
// which is a different thing from the value above: the panel gives it a picker,
// the scene file holds the target's id, and what the script receives is the
// live object.
//
// The end-to-end direction is what matters here -- an id set from outside has
// to arrive in C# as something a script can call Name on.
// A staged file is a copy of what is loaded right now, and the whole staged
// directory compiles. One left behind -- an object that was deleted, a script
// that became an asset -- belongs to nothing, and the class it declares comes
// back as a duplicate of whatever replaced it: "the namespace already contains
// a definition of NewScript1", from a file nobody can see.
TEST_F(PhantomDotNetTest, AStagedFileFromAPreviousSessionDoesNotCompile) {
  const fs::path staged =
      projectRoot / ".phantom" / "csharp" / "src" / "ghost.cs";
  fs::create_directories(staged.parent_path());
  writeScript(staged, "using PhantomEngine;\n"
                      "using PhantomEngine.Scene3d;\n"
                      "\n"
                      "public class Ghost : PhComponent3d\n"
                      "{\n"
                      "    [Export] public double Left = 1.0;\n"
                      "}\n");

  const fs::path file = projectRoot / "assets" / "scripts" / "Living.cs";
  const char *code = R"(using PhantomEngine;
using PhantomEngine.Scene3d;

public class Living : PhComponent3d
{
    [Export] public double Here = 1.0;
}
)";
  writeScript(file, code);

  PhScriptModuleSource source;
  source.id = "scripts/Living";
  source.code = code;
  source.path = file.string();
  const PhScriptModuleResult result = domain->loadModule(source);
  ASSERT_TRUE(result.success) << result.diagnostic;

  EXPECT_FALSE(fs::exists(staged)) << "the leftover was still compiled";
  EXPECT_EQ(PhTypeRegistry::findType("Ghost"), nullptr);

  fs::remove(file);
  domain->unloadModule("scripts/Living");
}

// `new` says "make one", which is the one thing that cannot happen to a
// singleton. The generated class says so: the parameterless constructor is
// private and the instance is named.
//
// It reached a script as public by accident rather than by decision -- Engine
// does not derive from PhObject, so it fell into the "value" branch, where
// things a script makes live.
TEST_F(PhantomDotNetTest, ASingletonIsNamedRatherThanBuilt) {
  const char *code = R"(using PhantomEngine;
using PhantomEngine.Scene3d;

public class Builder : PhComponent3d
{
    public string Built() => new global::PhantomEngine.PhEngine().TypeName;
}
)";
  const fs::path file = projectRoot / "assets" / "scripts" / "Builder.cs";
  writeScript(file, code);

  PhScriptModuleSource source;
  source.id = "scripts/Builder";
  source.code = code;
  source.path = file.string();

  const PhScriptModuleResult result = domain->loadModule(source);
  EXPECT_FALSE(result.success) << "a singleton was built with new";
  // For that reason and not another.
  EXPECT_NE(result.diagnostic.find("PhEngine"), std::string::npos)
      << result.diagnostic;

  fs::remove(file);
  domain->unloadModule("scripts/Builder");
}

// The generated API gives back the shape C# would have written: the engine's
// own C++ has findSubsystem<T>(), and the string is only how a *reflected* call
// can name a type, since nothing carries a template across the boundary.
TEST_F(PhantomDotNetTest, ASubsystemCanBeAskedForByItsType) {
  const char *code = R"(using PhantomEngine;
using PhantomEngine.Resource;
using PhantomEngine.Scene3d;

public class Finder : PhComponent3d
{
    public string Found()
    {
        var engine = global::PhantomEngine.PhEngine.Instance;
        var resources = engine.GetSubsystem<PhResourceServer>();
        return resources?.TypeName ?? "none";
    }

    // The same rule on a method that takes more than the name.
    public string Made()
    {
        var made = Node?.CreateComponent<PhMeshComponent3d>();
        return made?.TypeName ?? "none";
    }
}
)";

  PhScene3d scene;
  auto *node = scene.createNode("Finder Node");
  ASSERT_NE(node, nullptr);
  auto *component =
      dynamic_cast<PhComponent3d *>(node->createComponent("Component3d"));
  ASSERT_NE(component, nullptr);
  PhScriptHost::ensure(*component)
      .setScriptAsset(phTestScriptRef(code, "csharp"));
  ASSERT_TRUE(component->reloadScript())
      << PhScriptHost::ensure(*component).scriptDiagnostic();

  component->startNode();
  EXPECT_EQ(component->invoke("Found", {}).toString(), "ResourceServer");
  EXPECT_EQ(component->invoke("Made", {}).toString(), "MeshComponent3d");
  component->stopNode();
}

// A script hears what the engine tells, through the typed member the generated
// API gives every signal and through the untyped one; what it is handed is
// the event, read as the event's class.
TEST_F(PhantomDotNetTest, AScriptHearsTheEnginesSignals) {
  const char *code = R"(using PhantomEngine;
using PhantomEngine.Command;
using PhantomEngine.Scene3d;

public class Listener : PhComponent3d
{
    private readonly System.Collections.Generic.List<string> _heard = new();

    public string Listen()
    {
        var commands = global::PhantomEngine.PhEngine.Instance
            .GetSubsystem<PhCommandServer>();
        if (commands is null) return "no server";
        var typed = commands.HistoryChanged.Connect(
            e => _heard.Add($"typed {e.Cursor} {e.Size}"));
        var untyped = commands.Connect("historyChanged",
            e => _heard.Add($"untyped {(e as PhHistoryChangedEvent)?.Size}"));
        commands.Clear();
        commands.HistoryChanged.Disconnect(typed);
        commands.Disconnect("historyChanged", untyped);
        commands.Clear();
        // Sorted: a signal promises no order among its handlers.
        _heard.Sort(System.StringComparer.Ordinal);
        return string.Join(",", _heard);
    }
}
)";

  PhScene3d scene;
  auto *node = scene.createNode("Listener Node");
  ASSERT_NE(node, nullptr);
  auto *component =
      dynamic_cast<PhComponent3d *>(node->createComponent("Component3d"));
  ASSERT_NE(component, nullptr);
  PhScriptHost::ensure(*component)
      .setScriptAsset(phTestScriptRef(code, "csharp"));
  ASSERT_TRUE(component->reloadScript())
      << PhScriptHost::ensure(*component).scriptDiagnostic();

  component->startNode();
  EXPECT_EQ(component->invoke("Listen", {}).toString(), "typed 0 0,untyped 0");
  component->stopNode();
}

// Two scripts in one scene: the first is given the second's component and gets
// the script itself -- what it keeps, what it tells -- in its OnStart, though
// it starts before it.
TEST_F(PhantomDotNetTest, AScriptHearsWhatAnotherTells) {
  const char *code = R"(using System.Collections.Generic;
using System.ComponentModel;
using PhantomEngine;
using PhantomEngine.Core;
using PhantomEngine.Scene3d;

public enum Landing { Soft = 1, Hard = 2 }

public class Judge : PhComponent3d
{
    [Export] public Jumper? Jumper;
    [Export] public List<Jumper> Others = new();
    private readonly List<string> _heard = new();

    protected override void OnStart()
    {
        Jumper!.Landed.Connect(force => _heard.Add($"{force}"));
        Jumper.Bumped.Connect(() => _heard.Add("bump"));
        Jumper.Judged.Connect(landing => _heard.Add($"{landing}"));
    }

    public string Watch(Jumper who) => who.GetType().Name + who.Secret;
    public string Report() =>
        string.Join(",", _heard) + $" {Jumper?.Secret} {Others.Count}";
}

public class Jumper : PhComponent3d
{
    [Description("It came down, this hard.")] public Signal<double> Landed;
    public Signal Bumped;
    public Signal<Landing> Judged;
    public string Secret = "?";

    public void Arrive() => Secret = "!";

    public void Jump()
    {
        Landed.Emit(2);
        Bumped.Emit();
        Judged.Emit(Landing.Hard);
    }
}
)";
  const auto script = phTestScriptRef(code, "csharp");
  PhScene3d scene;
  const auto scripted = [&](const char *name) {
    auto *component = dynamic_cast<PhComponent3d *>(
        scene.createNode(name)->createComponent("Component3d"));
    PhScriptHost &host = PhScriptHost::ensure(*component);
    host.setScriptAsset(script);
    host.setScriptClass(name);
    EXPECT_TRUE(component->reloadScript()) << host.scriptDiagnostic();
    return component;
  };
  PhComponent3d *judge = scripted("Judge");
  PhComponent3d *jumper = scripted("Jumper");

  PhTypeInfo *type = PhTypeRegistry::findType("Jumper");
  ASSERT_NE(type, nullptr);
  const PhPropertyInfo *member = judge->typeInfo()->findProperty("Jumper");
  ASSERT_NE(member, nullptr) << "a class of the same assembly was not known";
  EXPECT_EQ(member->refType(), type);
  ASSERT_NE(judge->typeInfo()->findProperty("Others"), nullptr);
  EXPECT_EQ(judge->typeInfo()->findProperty("Others")->elementRefType(), type);
  const PhSignalInfo *landed = type->findSignal("Landed");
  ASSERT_NE(landed, nullptr);
  EXPECT_EQ(landed->eventType(), PhTypeRegistry::getType<double>());
  EXPECT_EQ(landed->meta(PhMeta::Description), "It came down, this hard.");
  ASSERT_NE(type->findSignal("Bumped"), nullptr);
  ASSERT_NE(type->findSignal("Bumped")->eventTypeId(), nullptr);
  EXPECT_EQ(*type->findSignal("Bumped")->eventTypeId(), typeid(void));
  ASSERT_NE(type->findSignal("Judged"), nullptr);
  EXPECT_EQ(type->findSignal("Judged")->eventType(),
            PhTypeRegistry::findType("Landing"));

  ASSERT_TRUE(judge->setProperty("Jumper", jumper->id()));
  std::vector<double> outside;
  const uint64_t connection = landed->connect(jumper, [&](const void *event) {
    outside.push_back(landed->copyEvent(event).toDouble());
  });

  scene.rootNode()->startNode();
  jumper->invoke("Arrive", {});
  jumper->invoke("Jump", {});
  EXPECT_EQ(judge->invoke("Report", {}).toString(), "2,bump,Hard ! 0");
  EXPECT_EQ(outside, (std::vector<double>{2.0}));
  EXPECT_EQ(judge
                ->invoke("Watch", {PhVariant::fromRawPtr(
                                      jumper, &typeid(PhComponent3d))})
                .toString(),
            "Jumper!");

  // Built anew, the one that was given it is given it again.
  ASSERT_TRUE(PhScriptHost::ensure(*jumper).attachScript());
  EXPECT_EQ(judge->invoke("Report", {}).toString(), "2,bump,Hard ? 0");

  landed->disconnect(jumper, connection);
  jumper->invoke("Jump", {});
  EXPECT_EQ(outside.size(), 1u);
  scene.rootNode()->stopNode();
}

// An enum the script declares becomes a reflected one, so the member gets a
// dropdown instead of a number to guess at -- and the script keeps seeing its
// own member, not the integer the engine stores.
TEST_F(PhantomDotNetTest, ScriptEnumsBecomeChoices) {
  const char *code = R"(using PhantomEngine;
using PhantomEngine.Scene3d;

public enum Season { Spring = 1, Summer = 2, Autumn = 3, Winter = 4 }

public class Calendar : PhComponent3d
{
    [Export] public Season Current = Season.Autumn;

    public string Named() => Current.ToString();
}
)";

  PhScene3d scene;
  auto *node = scene.createNode("Calendar Node");
  ASSERT_NE(node, nullptr);
  auto *component =
      dynamic_cast<PhComponent3d *>(node->createComponent("Component3d"));
  ASSERT_NE(component, nullptr);
  PhScriptHost::ensure(*component)
      .setScriptAsset(phTestScriptRef(code, "csharp"));
  ASSERT_TRUE(component->reloadScript())
      << PhScriptHost::ensure(*component).scriptDiagnostic();

  PhEnumInfo *declared = PhTypeRegistry::findEnumInfo("Season");
  ASSERT_NE(declared, nullptr)
      << "the script's enum did not reach the registry";
  EXPECT_EQ(declared->values().size(), 4u);
  EXPECT_EQ(declared->toString(3), "Autumn");
  EXPECT_EQ(declared->fromString("Winter"), 4);

  // Which enum the member holds, said the way a native property says it. This
  // is what the panel reads to build the dropdown.
  const PhPropertyInfo *property =
      component->typeInfo()->findProperty("Current");
  ASSERT_NE(property, nullptr);
  ASSERT_NE(property->enumInfo(), nullptr);
  EXPECT_EQ(property->enumInfo()->name(), "Season");
  EXPECT_EQ(component->getProperty("Current").toInt64(), 3);

  component->startNode();
  // The engine stores a number; the script is handed its own member back.
  EXPECT_EQ(component->invoke("Named", {}).toString(), "Autumn");
  EXPECT_TRUE(component->setProperty("Current", int64_t(1)));
  EXPECT_EQ(component->getProperty("Current").toInt64(), 1);
  EXPECT_EQ(component->invoke("Named", {}).toString(), "Spring");
  component->stopNode();
}

// A method says as much as its signature does, and a description is an
// attribute: XML comments do not survive the compile.
TEST_F(PhantomDotNetTest, AMethodSaysWhatItsSignatureSays) {
  const char *code = R"(using System.Collections.Generic;
using System.ComponentModel;
using PhantomEngine;
using PhantomEngine.Scene3d;

public enum SignedMood { Calm = 1, Wild = 4 }

[Description("Walks about.")]
public class Signed : PhComponent3d
{
    [Export, Description("How fast it goes.")] public double Speed = 2.0;

    [Description("Moves it on.")]
    public bool Advance(double distance, PhNode3d target, object loose,
                        List<double> marks, int? steps = null,
                        double speed = double.PositiveInfinity,
                        SignedMood mood = SignedMood.Wild) => true;

    public SignedMood Feel(SignedMood mood) => mood;
    public bool Endless(double rate = double.PositiveInfinity) =>
        double.IsInfinity(rate);
    public void Stop() { }
}
)";
  PhScene3d scene;
  auto *component = dynamic_cast<PhComponent3d *>(
      scene.createNode("Signed Node")->createComponent("Component3d"));
  ASSERT_NE(component, nullptr);
  PhScriptHost::ensure(*component)
      .setScriptAsset(phTestScriptRef(code, "csharp"));
  ASSERT_TRUE(component->reloadScript())
      << PhScriptHost::ensure(*component).scriptDiagnostic();

  PhTypeInfo *type = PhTypeRegistry::findType("Signed");
  ASSERT_NE(type, nullptr);
  EXPECT_EQ(type->meta(PhMeta::Description), "Walks about.");
  ASSERT_NE(type->findProperty("Speed"), nullptr);
  EXPECT_EQ(type->findProperty("Speed")->meta(PhMeta::Description),
            "How fast it goes.");
  PhTypeInfo *mood = PhTypeRegistry::findType("SignedMood");
  ASSERT_NE(mood, nullptr);

  const PhMethodInfo *advance = type->findMethod("Advance");
  ASSERT_NE(advance, nullptr);
  EXPECT_EQ(advance->meta(PhMeta::Description), "Moves it on.");
  EXPECT_EQ(advance->returnType(), PhTypeRegistry::getType<bool>());
  const std::vector<PhParameterInfo> &parameters = advance->parameters();
  ASSERT_EQ(parameters.size(), 7u);
  EXPECT_EQ(parameters[0].name(), "distance");
  EXPECT_EQ(parameters[0].type(), PhTypeRegistry::getType<double>());
  EXPECT_EQ(parameters[1].type(), PhTypeRegistry::findType("Node3d"));
  EXPECT_EQ(parameters[2].type(), nullptr);
  EXPECT_EQ(parameters[3].meta(PhMeta::ElementType), "double");
  EXPECT_FALSE(parameters[3].hasDefaultValue());
  EXPECT_EQ(parameters[4].type(), PhTypeRegistry::getType<int64_t>());
  EXPECT_TRUE(parameters[4].hasDefaultValue());
  EXPECT_TRUE(parameters[5].hasDefaultValue());
  EXPECT_EQ(parameters[6].type(), mood);
  EXPECT_EQ(parameters[6].defaultValue().toInt64(), 4);

  EXPECT_EQ(type->findMethod("Feel")->returnType(), mood);
  ASSERT_NE(type->findMethod("Stop")->returnTypeId(), nullptr);
  EXPECT_EQ(*type->findMethod("Stop")->returnTypeId(), typeid(void));

  component->startNode();
  EXPECT_EQ(component->invoke("Feel", {PhVariant(int64_t(1))}).toInt64(), 1);
  EXPECT_TRUE(component->invoke("Endless", {}).toBool())
      << "a default JSON has no word for came through as zero";
  component->stopNode();
}

TEST_F(PhantomDotNetTest, AnExportedObjectMemberReachesTheScriptAsTheObject) {
  const char *code = R"(using PhantomEngine;
using PhantomEngine.Core;
using PhantomEngine.Scene3d;

public class Watcher : PhComponent3d
{
    [Export] public PhObject? Target;

    public string TargetName() => Target?.Name ?? "none";
}
)";

  PhScene3d scene;
  auto *target = scene.createNode("Watched");
  auto *node = scene.createNode("Watcher Node");
  ASSERT_NE(target, nullptr);
  ASSERT_NE(node, nullptr);

  auto *component =
      dynamic_cast<PhComponent3d *>(node->createComponent("Component3d"));
  ASSERT_NE(component, nullptr);
  PhScriptHost::ensure(*component)
      .setScriptAsset(phTestScriptRef(code, "csharp"));
  ASSERT_TRUE(component->reloadScript())
      << PhScriptHost::ensure(*component).scriptDiagnostic();

  PhTypeInfo *type = component->typeInfo();
  ASSERT_NE(type, nullptr);
  const PhPropertyInfo *property = type->findProperty("Target");
  ASSERT_NE(property, nullptr) << "the exported object was not described";
  EXPECT_EQ(property->refType(), PhTypeRegistry::getType<PhObject>());

  ASSERT_TRUE(component->setProperty("Target", target->id()));
  // Stored as the id: that is what a scene file can hold.
  EXPECT_EQ(component->getProperty("Target").toString(), target->id());

  // ...and handed over as the object.
  component->startNode();
  EXPECT_EQ(component->invoke("TargetName", {}).toString(), "Watched")
      << "the script did not receive the object the id names";
  component->stopNode();
}

// A script keeps what it is handed -- here in a plain field, past the call
// that handed it over -- while the scene may delete the object at any time.
// Kept past its end, the object says it is gone and reads as nothing, instead
// of the script reaching freed memory.
TEST_F(PhantomDotNetTest, AKeptObjectThatWasDestroyedSaysSo) {
  const char *code = R"(using PhantomEngine;
using PhantomEngine.Core;
using PhantomEngine.Scene3d;

public class Keeper : PhComponent3d
{
    [Export] public PhObject? Target;
    private PhObject? _kept;

    public void Keep() => _kept = Target;
    public string KeptState() =>
        _kept is null ? "none" : _kept.IsAlive ? _kept.Name : "gone";
    public string ReadKept() => _kept?.Name ?? "null";
}
)";

  PhScene3d scene;
  auto *target = scene.createNode("Kept");
  auto *node = scene.createNode("Keeper Node");
  auto *component =
      dynamic_cast<PhComponent3d *>(node->createComponent("Component3d"));
  ASSERT_NE(component, nullptr);
  PhScriptHost::ensure(*component)
      .setScriptAsset(phTestScriptRef(code, "csharp"));
  ASSERT_TRUE(component->reloadScript())
      << PhScriptHost::ensure(*component).scriptDiagnostic();
  ASSERT_TRUE(component->setProperty("Target", target->id()));

  component->startNode();
  component->invoke("Keep", {});
  EXPECT_EQ(component->invoke("KeptState", {}).toString(), "Kept");

  scene.rootNode()->takeChild(target);
  EXPECT_EQ(component->invoke("KeptState", {}).toString(), "gone");
  // Read anyway: nothing comes back, and nothing is touched.
  EXPECT_EQ(component->invoke("ReadKept", {}).toString(), "");
  component->stopNode();
}

// A resource member: the other kind of reference. What the panel gives it is an
// asset picker rather than a list of scene objects, which is a different row --
// and the difference is decided here, by what the member's type derives from.
//
// It also pins the shape a script has to write. An engine object is not
// something `new` can produce, so a reference is declared and left null; the
// generated class says as much in its own documentation.
//
// That shape is why the class below has no method and no initialiser -- which
// is also a class with no executable code, and one of those used to load
// successfully and then not be there.
TEST_F(PhantomDotNetTest, AnExportedResourceMemberIsAnAssetReference) {
  const char *code = R"(using PhantomEngine;
using PhantomEngine.Resource;
using PhantomEngine.Scene3d;

public class Keeper : PhComponent3d
{
    [Export] public PhResource? Clip;
}
)";

  PhScene3d scene;
  auto *node = scene.createNode("Keeper Node");
  ASSERT_NE(node, nullptr);

  auto *component =
      dynamic_cast<PhComponent3d *>(node->createComponent("Component3d"));
  ASSERT_NE(component, nullptr);
  PhScriptHost::ensure(*component)
      .setScriptAsset(phTestScriptRef(code, "csharp"));
  ASSERT_TRUE(component->reloadScript())
      << PhScriptHost::ensure(*component).scriptDiagnostic();

  PhTypeInfo *type = component->typeInfo();
  ASSERT_NE(type, nullptr);
  const PhPropertyInfo *property = type->findProperty("Clip");
  ASSERT_NE(property, nullptr) << "the exported resource was not described";
  EXPECT_EQ(property->refType(), PhTypeRegistry::findType("Resource"));

  // What a script cannot write, and why the member above has no initialiser.
  const std::string resource =
      PhScriptStubGenerator::generateCSharpModule("Resource");
  EXPECT_NE(resource.find("protected PhResource() { }"), std::string::npos);
  EXPECT_NE(resource.find("a script refers to one rather than making one"),
            std::string::npos)
      << "nothing tells the author why `new PhResource()` will not compile";
}

// An exported reference is null until the editor fills it, so writing that is
// the truth about the member rather than a mistake:
//
//     [Export] public PhResource _resource = null;
//
// Annotations stay on -- the generated API is written with `?` and a script may
// write it -- but the warnings that would make every script carry a `?` or a
// `!` for the compiler's benefit are off. A file that wants them says
// `#nullable enable` at the top.
TEST_F(PhantomDotNetTest, ScriptsAreNotNaggedAboutNull) {
  const char *code = R"(using PhantomEngine;
using PhantomEngine.Core;
using PhantomEngine.Resource;
using PhantomEngine.Scene3d;

public class Unnagged : PhComponent3d
{
    [Export] public PhObject _obj = null;
    [Export] public PhResource _resource = null;
    [Export] public PhObject? _spelledOut;

    public void OnStart() { }
}
)";
  const fs::path file = projectRoot / "assets" / "scripts" / "Unnagged.cs";
  writeScript(file, code);

  PhScriptModuleSource source;
  source.id = "scripts/Unnagged";
  source.code = code;
  source.path = file.string();
  const PhScriptModuleResult loaded = domain->loadModule(source);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;

  // Both spellings compile, which is the point: neither form is the one the
  // project insists on.
  std::ifstream project(projectRoot / "PhantomScripts.csproj");
  const std::string text((std::istreambuf_iterator<char>(project)),
                         std::istreambuf_iterator<char>());
  EXPECT_NE(text.find("<Nullable>annotations</Nullable>"), std::string::npos)
      << "the decision lives in the generated project file";

  fs::remove(file);
  domain->unloadModule("scripts/Unnagged");
}

// Arrays and List<T>, which nothing crossed the bridge as before: a value was
// one of bool / int / double / string / object and a list was none of those.
//
// One engine type for every list -- there is no vector<T> to instantiate from a
// name learned at runtime -- so what a list holds travels beside it as the
// member's elementType, which is what the panel draws each row from.
// .NET's own names are declared too: ImplicitUsings is off, so a script that
// uses List<T> says which namespace it came from. Otherwise the one line an
// author writes is the one an analyzer calls unnecessary -- and a name the
// project supplies invisibly reads as if the engine had supplied it.
TEST_F(PhantomDotNetTest, SystemNamespacesAreDeclaredLikeAnyOther) {
  const char *code = R"(using System.Collections.Generic;
using PhantomEngine;
using PhantomEngine.Scene3d;

public class Counter : PhComponent3d
{
    [Export] public List<string> _names = new List<string> { "a" };
}
)";
  const fs::path file = projectRoot / "assets" / "scripts" / "Counter.cs";
  writeScript(file, code);

  PhScriptModuleSource source;
  source.id = "scripts/Counter";
  source.code = code;
  source.path = file.string();
  ASSERT_TRUE(domain->loadModule(source).success);

  const std::string line = "using System.Collections.Generic;\n";
  std::string without = code;
  without.erase(without.find(line), line.size());
  writeScript(file, without);
  source.code = without;
  const PhScriptModuleResult missing = domain->loadModule(source);
  EXPECT_FALSE(missing.success) << "List resolved without naming its namespace";
  EXPECT_NE(missing.diagnostic.find("List"), std::string::npos)
      << missing.diagnostic;

  fs::remove(file);
  domain->unloadModule("scripts/Counter");
}

TEST_F(PhantomDotNetTest, ExportedListsCrossInBothDirections) {
  const char *code = R"(using System.Collections.Generic;
using PhantomEngine;
using PhantomEngine.Math;
using PhantomEngine.Scene3d;

public class Listed : PhComponent3d
{
    [Export] public double[] _sizes = new double[] { 1.0, 2.0, 3.0 };
    [Export] public List<string> _names = new List<string> { "a", "b" };
    [Export] public PhVector2f[] _points = new PhVector2f[]
    {
        new PhVector2f(1.0, 2.0),
        new PhVector2f(3.0, 4.0),
    };

    public double SizeAt(long index) => _sizes[(int)index];
    public long NameCount() => _names.Count;
    public double PointY(long index) => _points[(int)index].Y;
}
)";

  PhScene3d scene;
  auto *node = scene.createNode("Listed Node");
  ASSERT_NE(node, nullptr);

  auto *component =
      dynamic_cast<PhComponent3d *>(node->createComponent("Component3d"));
  ASSERT_NE(component, nullptr);
  PhScriptHost::ensure(*component)
      .setScriptAsset(phTestScriptRef(code, "csharp"));
  ASSERT_TRUE(component->reloadScript())
      << PhScriptHost::ensure(*component).scriptDiagnostic();

  PhTypeInfo *type = component->typeInfo();
  ASSERT_NE(type, nullptr);

  // Described as a list of something, not as an untyped handle.
  const PhPropertyInfo *sizes = type->findProperty("_sizes");
  ASSERT_NE(sizes, nullptr) << "the exported array was not described";
  ASSERT_NE(sizes->type(), nullptr);
  EXPECT_TRUE(sizes->type()->isContainer());
  EXPECT_EQ(sizes->meta(PhMeta::ElementType), "double");
  EXPECT_EQ(type->findProperty("_names")->meta(PhMeta::ElementType), "string");
  EXPECT_EQ(type->findProperty("_points")->meta(PhMeta::ElementType),
            "Vector2f");

  // Coming out: the declared value, element by element.
  const PhVariant read = component->getProperty("_sizes");
  auto elements = read.getAs<std::vector<PhVariant>>();
  ASSERT_NE(elements, nullptr) << "the list did not arrive as a list";
  ASSERT_EQ(elements->size(), 3u);
  EXPECT_DOUBLE_EQ(elements->at(1).toDouble(), 2.0);

  // A list of engine values keeps being values, not handles that die with the
  // call: each element is copied on the way out, like a lone Vector2f.
  auto points =
      component->getProperty("_points").getAs<std::vector<PhVariant>>();
  ASSERT_NE(points, nullptr);
  ASSERT_EQ(points->size(), 2u);
  PhTypeInfo *vector = PhTypeRegistry::findType("Vector2f");
  ASSERT_NE(vector, nullptr);
  void *second = points->at(1).objectRef().get();
  ASSERT_NE(second, nullptr);
  EXPECT_FLOAT_EQ(
      static_cast<float>(vector->getPropertyValue(second, "y").toDouble()),
      4.0f);

  // Going in: what the panel writes has to reach the script's own field.
  auto written = std::make_shared<std::vector<PhVariant>>();
  written->push_back(PhVariant(7.5));
  written->push_back(PhVariant(8.5));
  ASSERT_TRUE(component->setProperty("_sizes", PhVariant(written)));

  component->startNode();
  EXPECT_EQ(component->invoke("NameCount", {}).toInteger(), 2);
  EXPECT_DOUBLE_EQ(
      component->invoke("SizeAt", {PhVariant(int64_t{1})}).toDouble(), 8.5);
  EXPECT_DOUBLE_EQ(
      component->invoke("PointY", {PhVariant(int64_t{0})}).toDouble(), 2.0);
  component->stopNode();
}

// The list the panel could not offer a row for: references to scene objects.
//
// Held as ids, like a single reference and for the same reasons, and resolved
// into the objects on the way to the script -- so what C# sees is a
// List<PhObject> whose elements answer to Name.
TEST_F(PhantomDotNetTest, AnExportedObjectListReachesTheScriptAsObjects) {
  const char *code = R"(using System.Collections.Generic;
using PhantomEngine;
using PhantomEngine.Core;
using PhantomEngine.Scene3d;

public class Gathered : PhComponent3d
{
    [Export] public List<PhObject> _objs = new List<PhObject>();

    public long Count() => _objs.Count;
    public string NameAt(long index) => _objs[(int)index]?.Name ?? "none";
}
)";

  PhScene3d scene;
  auto *first = scene.createNode("First");
  auto *second = scene.createNode("Second");
  auto *node = scene.createNode("Gatherer");
  ASSERT_NE(first, nullptr);
  ASSERT_NE(second, nullptr);
  ASSERT_NE(node, nullptr);

  auto *component =
      dynamic_cast<PhComponent3d *>(node->createComponent("Component3d"));
  ASSERT_NE(component, nullptr);
  PhScriptHost::ensure(*component)
      .setScriptAsset(phTestScriptRef(code, "csharp"));
  ASSERT_TRUE(component->reloadScript())
      << PhScriptHost::ensure(*component).scriptDiagnostic();

  const PhPropertyInfo *property = component->typeInfo()->findProperty("_objs");
  ASSERT_NE(property, nullptr);
  // A list of references, which is what the panel draws pickers and a + button
  // from. Without it the row was read-only and could not grow.
  EXPECT_EQ(property->elementRefType(), PhTypeRegistry::findType("Object"));

  auto ids = std::make_shared<std::vector<PhVariant>>();
  ids->push_back(PhVariant(first->id()));
  ids->push_back(PhVariant(second->id()));
  ASSERT_TRUE(component->setProperty("_objs", PhVariant(ids)));

  component->startNode();
  EXPECT_EQ(component->invoke("Count", {}).toInteger(), 2);
  EXPECT_EQ(component->invoke("NameAt", {PhVariant(int64_t{1})}).toString(),
            "Second");
  component->stopNode();
}

// A dictionary, which crosses as a list does -- key, value, key, value in one
// block -- so everything that walks or frees a list walks or frees a map.
//
// Keys travel as text: the engine's map is keyed by string, and what the keys
// mean is the script's business. Values are whatever the member holds,
// references included, which is the shape the panel draws a row for.
TEST_F(PhantomDotNetTest, ExportedDictionariesCrossInBothDirections) {
  const char *code = R"(using System.Collections.Generic;
using PhantomEngine;
using PhantomEngine.Core;
using PhantomEngine.Scene3d;

public class Mapped : PhComponent3d
{
    [Export] public Dictionary<string, double> _scores =
        new Dictionary<string, double> { { "a", 1.0 }, { "b", 2.0 } };
    [Export] public Dictionary<string, PhObject> _dict =
        new Dictionary<string, PhObject>();

    public double ScoreOf(string key) => _scores[key];
    public long ScoreCount() => _scores.Count;
    public string NameOf(string key) =>
        _dict.TryGetValue(key, out var found) ? found?.Name ?? "none" : "missing";
}
)";

  PhScene3d scene;
  auto *target = scene.createNode("Watched");
  auto *node = scene.createNode("Mapper");
  ASSERT_NE(target, nullptr);
  ASSERT_NE(node, nullptr);

  auto *component =
      dynamic_cast<PhComponent3d *>(node->createComponent("Component3d"));
  ASSERT_NE(component, nullptr);
  PhScriptHost::ensure(*component)
      .setScriptAsset(phTestScriptRef(code, "csharp"));
  ASSERT_TRUE(component->reloadScript())
      << PhScriptHost::ensure(*component).scriptDiagnostic();

  PhTypeInfo *type = component->typeInfo();
  ASSERT_NE(type, nullptr);
  const PhPropertyInfo *scores = type->findProperty("_scores");
  ASSERT_NE(scores, nullptr) << "the exported dictionary was not described";
  ASSERT_NE(scores->type(), nullptr);
  EXPECT_TRUE(scores->type()->isContainer());
  EXPECT_EQ(scores->meta(PhMeta::ElementType), "double");
  EXPECT_EQ(scores->meta(PhMeta::KeyType), "string");
  // A dictionary of references is one: the values are ids, like every other
  // object reference.
  EXPECT_EQ(type->findProperty("_dict")->elementRefType(),
            PhTypeRegistry::findType("Object"));

  // Coming out: the declared entries.
  auto declared = component->getProperty("_scores")
                      .getAs<std::map<std::string, PhVariant>>();
  ASSERT_NE(declared, nullptr) << "the dictionary did not arrive as one";
  ASSERT_EQ(declared->size(), 2u);
  EXPECT_DOUBLE_EQ(declared->at("b").toDouble(), 2.0);

  // Going in: values and keys both.
  auto written = std::make_shared<std::map<std::string, PhVariant>>();
  written->emplace("only", PhVariant(9.5));
  ASSERT_TRUE(component->setProperty("_scores", PhVariant(written)));

  auto references = std::make_shared<std::map<std::string, PhVariant>>();
  references->emplace("home", PhVariant(target->id()));
  ASSERT_TRUE(component->setProperty("_dict", PhVariant(references)));

  component->startNode();
  EXPECT_EQ(component->invoke("ScoreCount", {}).toInteger(), 1);
  EXPECT_DOUBLE_EQ(
      component->invoke("ScoreOf", {PhVariant(std::string("only"))}).toDouble(),
      9.5);
  // The reference resolved on the way in, under the key it was filed under.
  EXPECT_EQ(
      component->invoke("NameOf", {PhVariant(std::string("home"))}).toString(),
      "Watched");
  component->stopNode();
}

namespace {

void setEnvironment(const char *name, const std::string &value) {
#ifdef _WIN32
  _putenv_s(name, value.c_str());
#else
  if (value.empty())
    unsetenv(name);
  else
    setenv(name, value.c_str(), 1);
#endif
}

void waitForPackages(PhScriptPackageServer &packages) {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::minutes(3);
  while (packages.busy() && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
}

} // namespace

// A project lists a NuGet package; dotnet restores it against a lock at the
// project root, and the next build references it, copies it beside the
// scripts and loads it into their context. A feed of the test's own and a
// cache of its own: no network, and nothing left in the user's NuGet cache.
TEST_F(PhantomDotNetTest, AProjectsNuGetPackageReachesItsScripts) {
  auto &packages = PhEngine::instance().getSubsystem<PhScriptPackageServer>();
  const auto languages = packages.languages();
  ASSERT_NE(std::ranges::find(languages, "csharp"), languages.end());

  const fs::path library = projectRoot / "probe-source";
  const fs::path feed = projectRoot / "feed";
  const fs::path script = projectRoot / "assets" / "scripts" / "UsesProbe.cs";
  setEnvironment("NUGET_PACKAGES", (projectRoot / "nuget-cache").string());
  // Whatever happens, the rest of the suite builds this project after.
  struct Restore {
    fs::path root, script;
    ~Restore() {
      std::error_code error;
      fs::remove(script, error);
      fs::remove(root / "nuget.config", error);
      auto *settings = PhEngine::instance().findSubsystem<PhSettingsServer>();
      settings->setValue(
          PhTypeRegistry::findType("CSharpPackageSettings"), "packages",
          PhVariant(std::make_shared<std::vector<PhScriptPackage>>()));
      waitForPackages(
          PhEngine::instance().getSubsystem<PhScriptPackageServer>());
      setEnvironment("NUGET_PACKAGES", "");
    }
  } restore{projectRoot, script};

  // Only the feed: nothing asks nuget.org.
  writeScript(projectRoot / "nuget.config",
              "<configuration><packageSources><clear />"
              "</packageSources></configuration>\n");
  writeScript(library / "Probe.cs",
              "namespace Phantom.Probe { public static class Probe "
              "{ public static int Value => 42; } }\n");
  writeScript(library / "Phantom.Probe.csproj",
              "<Project Sdk=\"Microsoft.NET.Sdk\"><PropertyGroup>"
              "<TargetFramework>net11.0</TargetFramework>"
              "<PackageId>Phantom.Probe</PackageId><Version>1.0.0</Version>"
              "</PropertyGroup></Project>\n");
  PhProcess pack;
  ASSERT_TRUE(pack.start(PH_DOTNET_CLI,
                         {"pack", (library / "Phantom.Probe.csproj").string(),
                          "-o", feed.string(), "--nologo"}));
  std::string line, packed;
  while (pack.readLine(line))
    packed += line + "\n";
  ASSERT_EQ(pack.wait(), 0) << packed;

  auto &settings = PhEngine::instance().getSubsystem<PhSettingsServer>();
  ASSERT_TRUE(settings.setValue(
      PhTypeRegistry::findType("CSharpPackageSettings"), "packages",
      PhVariant(std::make_shared<std::vector<PhScriptPackage>>(
          std::vector<PhScriptPackage>{{.name = "Phantom.Probe",
                                        .version = "1.0.0",
                                        .source = "feed"}}))));
  waitForPackages(packages);
  const PhScriptPackageStatus status = packages.status("csharp");
  ASSERT_EQ(status.state, PhScriptPackageState::Ready)
      << status.diagnostic.message << "\n"
      << status.output;
  ASSERT_EQ(status.locked.size(), 1u);
  EXPECT_EQ(status.locked[0].name, "Phantom.Probe");
  EXPECT_EQ(status.locked[0].version, "1.0.0");
  EXPECT_TRUE(fs::exists(projectRoot / "packages.lock.json"));

  // The default is read by making one, so the package's code ran in the
  // scripts' context.
  const char *code = R"(using PhantomEngine;
using PhantomEngine.Scene3d;

public class UsesProbe : PhComponent3d
{
    [Export] public double Value = Phantom.Probe.Probe.Value;
}
)";
  writeScript(script, code);
  PhScriptModuleSource source;
  source.id = "scripts/UsesProbe";
  source.code = code;
  source.path = script.string();
  const PhScriptModuleResult result = domain->loadModule(source);
  ASSERT_TRUE(result.success) << result.diagnostic;
  ASSERT_EQ(result.classes.size(), 1u);
  const PhScriptProperty *value = result.classes[0].findProperty("Value");
  ASSERT_NE(value, nullptr);
  EXPECT_DOUBLE_EQ(value->defaultValue.toDouble(), 42.0);
  EXPECT_TRUE(fs::exists(projectRoot / ".phantom" / "csharp" / "bin" /
                         "Phantom.Probe.dll"));

  // Off the list, the build no longer references it.
  ASSERT_TRUE(packages.remove("csharp", "Phantom.Probe"));
  waitForPackages(packages);
  EXPECT_FALSE(fs::exists(projectRoot / "packages.lock.json"));
  const PhScriptModuleResult without = domain->loadModule(source);
  EXPECT_FALSE(without.success);
  EXPECT_NE(without.diagnostic.find("Phantom"), std::string::npos)
      << without.diagnostic;
}

// A company's NuGet feed that takes a password: listed in the project, written
// as nuget.config beside it with no secret in it; this machine's secret goes
// to dotnet in its environment.
TEST_F(PhantomDotNetTest, PackagesComeFromAFeedThatTakesASecret) {
  auto &packages = PhEngine::instance().getSubsystem<PhScriptPackageServer>();
  auto &settings = PhEngine::instance().getSubsystem<PhSettingsServer>();
  PhTypeInfo *section = PhTypeRegistry::findType("CSharpPackageSettings");
  const fs::path library = projectRoot / "company-source";
  const fs::path packed = projectRoot / "company-packed";
  setEnvironment("NUGET_PACKAGES", (projectRoot / "nuget-cache").string());
  setEnvironment("NUGET_HTTP_CACHE_PATH",
                 (projectRoot / "nuget-http-cache").string());
  struct Restore {
    PhTypeInfo *section;
    ~Restore() {
      auto *settings = PhEngine::instance().findSubsystem<PhSettingsServer>();
      settings->setValue(
          section, "packages",
          PhVariant(std::make_shared<std::vector<PhScriptPackage>>()));
      settings->setValue(
          section, "indexes",
          PhVariant(std::make_shared<std::vector<PhScriptPackageIndex>>()));
      waitForPackages(
          PhEngine::instance().getSubsystem<PhScriptPackageServer>());
      PhSettingsServer::section<PhCredentialSettings>()->secrets.erase(
          "company-nuget");
      setEnvironment("NUGET_PACKAGES", "");
      setEnvironment("NUGET_HTTP_CACHE_PATH", "");
    }
  } restore{section};

  writeScript(library / "Company.cs",
              "namespace Phantom.Company { public static class Company "
              "{ public static int Value => 7; } }\n");
  writeScript(library / "Phantom.Company.csproj",
              "<Project Sdk=\"Microsoft.NET.Sdk\"><PropertyGroup>"
              "<TargetFramework>net11.0</TargetFramework>"
              "<PackageId>Phantom.Company</PackageId><Version>1.0.0</Version>"
              "</PropertyGroup></Project>\n");
  PhProcess pack;
  ASSERT_TRUE(pack.start(PH_DOTNET_CLI,
                         {"pack", (library / "Phantom.Company.csproj").string(),
                          "-o", packed.string(), "--nologo"}));
  std::string line, said;
  while (pack.readLine(line))
    said += line + "\n";
  ASSERT_EQ(pack.wait(), 0) << said;
  std::string nupkg;
  {
    std::ifstream in(packed / "Phantom.Company.1.0.0.nupkg", std::ios::binary);
    nupkg.assign(std::istreambuf_iterator<char>(in), {});
  }
  ASSERT_FALSE(nupkg.empty());

  // A NuGet v3 feed of the least restore needs, behind Basic auth.
  const std::string authorization = "Basic " + phBase64Encode("me:s3cret");
  std::atomic<int> served = 0;
  const auto allowed = [&](const PhHttpServer::Request &request,
                           PhHttpServer::Reply &reply) {
    if (request.header("Authorization") == authorization) {
      ++served;
      return true;
    }
    reply.set(401, "who are you");
    reply.headers.emplace_back("WWW-Authenticate", "Basic realm=\"company\"");
    return false;
  };
  PhHttpServer server;
  std::string base;
  server.get("/v3/index.json", [&](const PhHttpServer::Request &request,
                                   PhHttpServer::Reply &reply) {
    if (allowed(request, reply))
      reply.set(200,
                "{\"version\":\"3.0.0\",\"resources\":[{\"@id\":\"" + base +
                    "/v3/flat/\",\"@type\":\"PackageBaseAddress/3.0.0\"}]}",
                "application/json");
  });
  server.get(
      "/v3/flat/phantom.company/index.json",
      [&](const PhHttpServer::Request &request, PhHttpServer::Reply &reply) {
        if (allowed(request, reply))
          reply.set(200, "{\"versions\":[\"1.0.0\"]}", "application/json");
      });
  server.get(
      "/v3/flat/phantom.company/1.0.0/phantom.company.1.0.0.nupkg",
      [&](const PhHttpServer::Request &request, PhHttpServer::Reply &reply) {
        if (allowed(request, reply))
          reply.set(200, nupkg, "application/octet-stream");
      });
  ASSERT_TRUE(server.start(PhEndpoint(PhIpAddress::loopback(), 0)));
  base = "http://127.0.0.1:" + std::to_string(server.port());

  // In nuget.org's place: nothing asks the internet.
  ASSERT_TRUE(settings.setValue(
      section, "indexes",
      PhVariant(std::make_shared<std::vector<PhScriptPackageIndex>>(
          std::vector<PhScriptPackageIndex>{{.name = "company",
                                             .url = base + "/v3/index.json",
                                             .credential = "company-nuget",
                                             .replacesDefault = true}}))));
  // No secret on this machine: it says which.
  ASSERT_TRUE(settings.setValue(
      section, "packages",
      PhVariant(std::make_shared<std::vector<PhScriptPackage>>(
          std::vector<PhScriptPackage>{{.name = "Phantom.Company",
                                        .version = "1.0.0",
                                        .source = "company"}}))));
  waitForPackages(packages);
  PhScriptPackageStatus status = packages.status("csharp");
  EXPECT_EQ(status.state, PhScriptPackageState::Failed);
  EXPECT_NE(status.diagnostic.message.find("company-nuget"), std::string::npos)
      << status.diagnostic.message;

  PhSettingsServer::section<PhCredentialSettings>()->secrets["company-nuget"] =
      "me:s3cret";
  packages.sync("csharp");
  waitForPackages(packages);
  status = packages.status("csharp");
  ASSERT_EQ(status.state, PhScriptPackageState::Ready)
      << status.diagnostic.message << "\n"
      << status.output;
  ASSERT_EQ(status.locked.size(), 1u);
  EXPECT_EQ(status.locked[0].name, "Phantom.Company");
  EXPECT_GE(served.load(), 2);

  std::string config;
  {
    std::ifstream in(projectRoot / "nuget.config");
    config.assign(std::istreambuf_iterator<char>(in), {});
  }
  EXPECT_NE(config.find(base + "/v3/index.json"), std::string::npos) << config;
  EXPECT_NE(config.find("<clear />"), std::string::npos) << config;
  EXPECT_EQ(config.find("s3cret"), std::string::npos) << config;

  // No indexes, no nuget.config of ours.
  ASSERT_TRUE(settings.setValue(
      section, "packages",
      PhVariant(std::make_shared<std::vector<PhScriptPackage>>())));
  ASSERT_TRUE(settings.setValue(
      section, "indexes",
      PhVariant(std::make_shared<std::vector<PhScriptPackageIndex>>())));
  waitForPackages(packages);
  EXPECT_FALSE(fs::exists(projectRoot / "nuget.config"));
  server.stop();
}

// An edit made while the compiler ran is older than the assembly. MSBuild,
// which goes by time, would take it for built: this one does not compile.
TEST_F(PhantomDotNetTest, AnEditOlderThanTheBuildIsStillCompiled) {
  const fs::path file = projectRoot / "assets" / "scripts" / "Racing.cs";
  const std::string code = R"(using PhantomEngine;
using PhantomEngine.Scene3d;

public class Racing : PhComponent3d
{
}
)";
  writeScript(file, code);
  PhScriptModuleSource source;
  source.id = "scripts/Racing";
  source.code = code;
  source.path = file.string();
  ASSERT_TRUE(domain->loadModule(source).success);

  const auto before = fs::last_write_time(file);
  source.code = code + "this does not compile\n";
  writeScript(file, source.code);
  fs::last_write_time(file, before);
  EXPECT_FALSE(domain->loadModule(source).success);

  std::error_code error;
  fs::remove(file, error);
}

// A script read while a build that began without it is still running waits for
// one that has it, and is not taken for a script with no classes.
TEST_F(PhantomDotNetTest, AScriptReadDuringABuildIsInTheNextOne) {
  const auto sourceOf = [](const std::string &name) {
    PhScriptModuleSource source;
    source.id = "scripts/" + name;
    // With a method: where a class without any is, the assembly does not say.
    source.code =
        "using PhantomEngine.Scene3d;\n\npublic class " + name +
        " : PhComponent3d\n{\n    public int Value() { return 1; }\n}\n";
    source.path =
        (projectRoot / "assets" / "scripts" / (name + ".cs")).string();
    return source;
  };
  const PhScriptModuleSource early = sourceOf("Early");
  writeScript(early.path, early.code);
  domain->stageModule(early);
  ASSERT_FALSE(domain->prepareBuild(false));

  // Time for the build to have listed its files. Too little and it takes the
  // second script along: the test then passes without having tested anything.
  std::this_thread::sleep_for(std::chrono::milliseconds(1500));
  const PhScriptModuleSource late = sourceOf("Late");
  writeScript(late.path, late.code);
  const PhScriptModuleResult result = domain->loadModule(late);
  ASSERT_TRUE(result.success) << result.diagnostic;
  ASSERT_EQ(result.classes.size(), 1u);
  EXPECT_EQ(result.classes[0].name, "Late");

  std::error_code error;
  for (const PhScriptModuleSource *source : {&early, &late}) {
    domain->unloadModule(source->id);
    fs::remove(source->path, error);
  }
}

// A build records what it was made from by content, so where no SDK is -- an
// export -- the assembly that came with the project is known to be of the
// scripts there, wherever the project was built. Another script is not.
TEST_F(PhantomDotNetTest, ABuildIsKnownForItsSourcesWhereverTheProjectIs) {
  const fs::path file = projectRoot / "assets" / "scripts" / "Shipped.cs";
  const std::string code = R"(using PhantomEngine;
using PhantomEngine.Scene3d;

public class Shipped : PhComponent3d
{
    [Export] public double Speed = 1.0;
}
)";
  writeScript(file, code);
  PhScriptModuleSource source;
  source.id = "scripts/Shipped";
  source.code = code;
  source.path = file.string();
  ASSERT_TRUE(domain->loadModule(source).success);

  const std::string buildRoot =
      PhCSharpProject::buildRootOf(projectRoot.string());
  const PhCSharpProject here("", projectRoot.string(), buildRoot);
  EXPECT_FALSE(here.canBuild());
  EXPECT_TRUE(here.prebuiltMatches());

  // An edit the build did not see is not built, though the file is older
  // than the build: one made while the compiler ran.
  EXPECT_TRUE(here.isUpToDate());
  const auto written = fs::last_write_time(file);
  writeScript(file, std::string(code) + "// while building\n");
  fs::last_write_time(file, written);
  EXPECT_FALSE(here.isUpToDate());
  writeScript(file, code);
  fs::last_write_time(file, written);
  EXPECT_TRUE(here.isUpToDate());

  // What an export carries: the assets and the build.
  const fs::path moved = projectRoot.parent_path() /
                         (projectRoot.filename().string() + "-exported");
  fs::remove_all(moved);
  fs::create_directories(moved / ".phantom" / "csharp");
  fs::copy(projectRoot / "assets", moved / "assets",
           fs::copy_options::recursive);
  fs::copy(fs::path(buildRoot) / "bin", moved / ".phantom" / "csharp" / "bin",
           fs::copy_options::recursive);
  const PhCSharpProject there("", moved.string(),
                              PhCSharpProject::buildRootOf(moved.string()));
  EXPECT_TRUE(there.prebuiltMatches());

  writeScript(moved / "assets" / "scripts" / "Shipped.cs",
              std::string(code) + "// changed\n");
  EXPECT_FALSE(there.prebuiltMatches());
  std::error_code error;
  fs::remove_all(moved, error);
  fs::remove(file, error);
}

#ifndef _WIN32
// A dotnet that fails without a word is a build that failed, not one of
// scripts without classes.
TEST(PhantomCSharpProjectTest, ABuildThatFailsWithoutAWordSaysSo) {
  const fs::path root = makeProject();
  const fs::path dotnet = root / "sdks" / "dotnet";
  fs::create_directories(root / "sdks" / "sdk" / "11.0.100");
  writeScript(dotnet, "#!/bin/sh\nexit 3\n");
  fs::permissions(dotnet, fs::perms::owner_all);

  PhCSharpProject project(dotnet.string(), root.string(),
                          PhCSharpProject::buildRootOf(root.string()));
  ASSERT_TRUE(project.canBuild());
  const PhCSharpProject::BuildResult built = project.build();
  EXPECT_FALSE(built.success);
  EXPECT_NE(built.diagnostic.find("exited with 3"), std::string::npos)
      << built.diagnostic;
  EXPECT_NE(built.diagnostic.find("PhantomScripts.csproj"), std::string::npos)
      << built.diagnostic;

  std::error_code error;
  fs::remove_all(root, error);
}
#endif
