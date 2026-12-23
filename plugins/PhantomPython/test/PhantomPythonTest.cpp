#include <PhEngine.hpp>
#include <ai/PhToolCatalog.hpp>
#include <asset/PhAssetServer.hpp>
#include <core/PhBase64.hpp>
#include <core/PhLog.hpp>
#include <core/PhObject.hpp>
#include <core/PhObjectMeta.hpp>
#include <graph/PhChannels.hpp>
#include <network/PhHttpServer.hpp>
#include <network/PhWebhookSignature.hpp>
#include <os/PhFilePath.hpp>
#include <plugin/PhPluginManifest.hpp>
#include <plugin/PhPluginServer.hpp>
#include <reflection/PhPropertyInfo.hpp>
#include <reflection/PhReflection.hpp>
#include <reflection/PhSignalInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <resource/PhResourceServer.hpp>
#include <resource/script/PhScriptResource.hpp>
#include <resource/text/PhTextResource.hpp>
#include <scene/3d/PhComponent3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scene/PhSceneRuntime.hpp>
#include <scene/PhSceneServer.hpp>
#include <scene/composite/PhLayer.hpp>
#include <scene/composite/PhLayerComponent.hpp>
#include <scripting/PhScriptHost.hpp>
#include <scripting/PhScriptInstance.hpp>
#include <scripting/PhScriptMeta.hpp>
#include <scripting/PhScriptNaming.hpp>
#include <scripting/PhScriptPackageServer.hpp>
#include <scripting/PhScriptStubGenerator.hpp>
#include <scripting/PhScriptType.hpp>
#include <scripting/PhScriptTypes.hpp>
#include <scripting/PhScriptingServer.hpp>
#include <settings/PhCredentialSettings.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhTestScripts.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

enum class PhPythonBindingProbeMode { Auto = 0, Manual = 1 };

class PhPythonBindingProbe : public PhObject {
public:
  PhPythonBindingProbeMode mode = PhPythonBindingProbeMode::Auto;

  PhPythonBindingProbe() = default;
  explicit PhPythonBindingProbe(PhPythonBindingProbeMode value) : mode(value) {}

  PhPythonBindingProbeMode setMode(PhPythonBindingProbeMode value) {
    mode = value;
    return mode;
  }
};

// Says which thread last read or wrote its property.
std::atomic<std::thread::id> gThreadProbeTouchedOn;

class PhThreadProbeComponent : public PhComponent3d {
public:
  int probe() const {
    gThreadProbeTouchedOn = std::this_thread::get_id();
    return _probe;
  }
  void setProbe(int value) {
    gThreadProbeTouchedOn = std::this_thread::get_id();
    _probe = value;
  }

private:
  int _probe = 0;
};

// An object with a bit of everything a binding has to carry: properties that
// are written and one that is not, methods with and without arguments, records
// and lists returned. It runs Python in globals of its own.
class PhPythonRunner : public PhObject {
public:
  std::string language = "python";
  std::string label;

  const std::vector<PhScriptResult> &results() const { return _results; }

  PhScriptResult submit(const std::string &code) {
    return submitWithContext(code, {});
  }
  PhScriptResult submitWithContext(const std::string &code,
                                   const PhScriptContext &context) {
    _results.push_back(
        server().runStringWithContext(code, language, scoped(context)));
    return _results.back();
  }
  PhScriptCompletionResult complete(const std::string &code, int64_t cursor) {
    return server().completeWithContext(code, language, cursor, scoped({}));
  }
  void clearResults() { _results.clear(); }

private:
  static PhScriptingServer &server() {
    return PhEngine::instance().getSubsystem<PhScriptingServer>();
  }
  PhScriptContext scoped(PhScriptContext context) const {
    context.setValue(PhScriptContext::ScopeName, "runner:" + id());
    return context;
  }

  std::vector<PhScriptResult> _results;
};

// Hands out objects it keeps.
class PhPythonRunnerPool : public PhObject {
public:
  std::shared_ptr<PhPythonRunner> createRunner(const std::string &id) {
    auto &runner = _runners[id];
    if (!runner)
      runner = std::make_shared<PhPythonRunner>();
    return runner;
  }
  std::shared_ptr<PhPythonRunner> findRunner(const std::string &id) const {
    const auto it = _runners.find(id);
    return it != _runners.end() ? it->second : nullptr;
  }

private:
  std::map<std::string, std::shared_ptr<PhPythonRunner>> _runners;
};

void registerPythonBindingProbe() {
  static std::once_flag once;
  std::call_once(once, [] {
    PhType<PhPythonRunner>("PythonRunner")
        .module("Scripting")
        .constructor<>()
        .base<PhObject>()
        .property("language", &PhPythonRunner::language)
        .property("label", &PhPythonRunner::label)
        .readOnlyProperty("results", &PhPythonRunner::results)
        .method("submit", &PhPythonRunner::submit)
        .params({"code"})
        .method("submitWithContext", &PhPythonRunner::submitWithContext)
        .params({"code", "context"})
        .method("complete", &PhPythonRunner::complete)
        .params({"code", "cursor"})
        .defaults({-1})
        .method("clearResults", &PhPythonRunner::clearResults);
    PhType<PhPythonRunnerPool>("PythonRunnerPool")
        .module("Scripting")
        .constructor<>()
        .base<PhObject>()
        .method("createRunner", &PhPythonRunnerPool::createRunner)
        .params({"id"})
        .method("findRunner", &PhPythonRunnerPool::findRunner)
        .params({"id"});

    PhType<PhThreadProbeComponent>("ThreadProbeComponent")
        .constructor<>()
        .base<PhComponent3d>()
        .property("probe", &PhThreadProbeComponent::probe,
                  &PhThreadProbeComponent::setProbe);

    PhEnum<PhPythonBindingProbeMode>("PythonBindingProbeMode")
        .value("Auto", PhPythonBindingProbeMode::Auto)
        .value("Manual", PhPythonBindingProbeMode::Manual);

    PhType<PhPythonBindingProbe>("PythonBindingProbe")
        .constructor<>()
        .constructor<PhPythonBindingProbeMode>()
        .params({"mode"})
        .base<PhObject>()
        .property("mode", &PhPythonBindingProbe::mode)
        .method("setMode", &PhPythonBindingProbe::setMode)
        .params({"mode"});
  });
}

// Reads what actually reached the log rather than standing in for it.
class PhPythonLogProbe : public PhLog::Sink {
public:
  bool sawLine(const std::string &text) {
    std::lock_guard lock(_mutex);
    return std::ranges::find(_lines, text) != _lines.end();
  }

  void write(const PhLog::Record &record) override {
    std::lock_guard lock(_mutex);
    _lines.emplace_back(record.message);
  }

private:
  std::mutex _mutex;
  std::vector<std::string> _lines;
};

} // namespace

class PhantomPythonTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    if (!PhEngine::instance().initialize()) {
      FAIL() << "Failed to initialize PhantomEngine";
    }
    registerPythonBindingProbe();
  }

  static void TearDownTestSuite() { PhEngine::instance().finalize(); }

  void SetUp() override {
    scriptingServer = PhEngine::instance().findSubsystem<PhScriptingServer>();
    if (!scriptingServer || !scriptingServer->hasLanguage("python")) {
      FAIL() << "Python not available";
    }
  }

  PhScriptingServer *scriptingServer = nullptr;
};

// What a script prints has to reach the engine log. Before this, a print()
// from a component's on_start only existed on the process stdout -- which for a
// GUI build is nowhere anybody can see.
TEST_F(PhantomPythonTest, PrintReachesTheEngineLog) {
  auto sink = std::make_shared<PhPythonLogProbe>();
  PhLog::addSink(sink);

  // Not through runString: that captures the output for its result, so this has
  // to be a call the way a lifecycle hook arrives.
  auto domain = scriptingServer->domain("python");
  ASSERT_NE(domain, nullptr);

  PhScriptModuleSource source;
  source.id = "log_probe";
  source.code = "from PhantomEngine.Scene3d import PhComponent3d\n"
                "\n"
                "class Talker(PhComponent3d):\n"
                "    def on_start(self):\n"
                "        print('from a script')\n";

  const PhScriptModuleResult loaded = domain->loadModule(source);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;

  // A real host: the Python domain binds the instance to the object it runs on.
  PhObject host;
  auto instance = domain->instantiate("Talker", &host);
  ASSERT_NE(instance, nullptr);
  instance->call("on_start", {});

  EXPECT_TRUE(sink->sawLine("[python] from a script"))
      << "the script's output never reached the log";
}

namespace {

// Keeps where each message said it came from.
class PhPythonPlaceProbe : public PhLog::Sink {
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

// A script failure is logged at the script's own line, so the Log panel can
// open it there. Before, the module ran as an anonymous string and every
// failure pointed at the C++ line that caught it.
TEST_F(PhantomPythonTest, AFailingHookIsLoggedAtTheScriptLine) {
  auto sink = std::make_shared<PhPythonPlaceProbe>();
  PhLog::addSink(sink);
  auto domain = scriptingServer->domain("python");
  ASSERT_NE(domain, nullptr);

  const std::filesystem::path file =
      std::filesystem::temp_directory_path() / "phantom_place_probe.py";
  PhScriptModuleSource source;
  source.id = "place_probe";
  source.path = file.string();
  source.code = "from PhantomEngine.Scene3d import PhComponent3d\n"
                "\n"
                "class Faulty(PhComponent3d):\n"
                "    def on_start(self):\n"
                "        raise RuntimeError('broken')\n";
  std::ofstream(file) << source.code;

  const PhScriptModuleResult loaded = domain->loadModule(source);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;
  PhObject host;
  auto instance = domain->instantiate("Faulty", &host);
  ASSERT_NE(instance, nullptr);
  instance->call("on_start", {});

  const auto entries = sink->entries();
  const auto failure = std::ranges::find_if(entries, [](const auto &entry) {
    return entry.text.find("broken") != std::string::npos;
  });
  ASSERT_NE(failure, entries.end()) << "the failure was not logged";
  EXPECT_EQ(std::filesystem::path(failure->file), file);
  EXPECT_EQ(failure->line, 5);

  domain->unloadModule("place_probe");
  std::filesystem::remove(file);
}

TEST_F(PhantomPythonTest, ASyntaxErrorNamesItsLine) {
  auto domain = scriptingServer->domain("python");
  ASSERT_NE(domain, nullptr);

  const std::filesystem::path file =
      std::filesystem::temp_directory_path() / "phantom_syntax_probe.py";
  PhScriptModuleSource source;
  source.id = "syntax_probe";
  source.path = file.string();
  source.code = "x = 1\n"
                "def broken(:\n";

  const PhScriptModuleResult loaded = domain->loadModule(source);
  ASSERT_FALSE(loaded.success);
  ASSERT_EQ(loaded.diagnostics.size(), 1u);
  EXPECT_EQ(std::filesystem::path(loaded.diagnostics[0].file), file);
  EXPECT_EQ(loaded.diagnostics[0].line, 2);
}

// Describing a script must not run it. This is the whole reason the Python
// backend reads classes out of the syntax tree instead of executing the module:
// listing a script's classes happens whenever the asset browser shows it or a
// file is saved, and none of that is the user asking for the script to run.
TEST_F(PhantomPythonTest, DescribingAScriptDoesNotRunIt) {
  auto domain = scriptingServer->domain("python");
  ASSERT_NE(domain, nullptr);

  // A module-level side effect visible from here without touching Python: the
  // file exists if and only if the module body ran.
  const std::filesystem::path marker =
      std::filesystem::temp_directory_path() / "phantom_script_ran.marker";
  std::filesystem::remove(marker);
  const auto didRun = [&marker] { return std::filesystem::exists(marker); };

  PhScriptModuleSource source;
  source.id = "not_run_probe";
  source.code = "from PhantomEngine.Scene3d import PhComponent3d\n"
                "open(r'" +
                marker.string() +
                "', 'w').close()\n"
                "\n"
                "class Quiet(PhComponent3d):\n"
                "    speed: float = 90.0\n"
                "    label = 'idle'\n"
                "\n"
                "    def on_start(self):\n"
                "        pass\n";

  const PhScriptModuleResult loaded = domain->loadModule(source);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;

  // The class is fully described...
  ASSERT_EQ(loaded.classes.size(), 1u);
  const PhScriptClass &cls = loaded.classes.front();
  EXPECT_EQ(cls.name, "Quiet");
  EXPECT_EQ(cls.baseTypeName, "Component3d");
  ASSERT_NE(cls.findProperty("speed"), nullptr);
  EXPECT_DOUBLE_EQ(cls.findProperty("speed")->defaultValue.toDouble(), 90.0);
  ASSERT_NE(cls.findProperty("label"), nullptr);
  EXPECT_EQ(cls.findProperty("label")->defaultValue.toString(), "idle");
  EXPECT_TRUE(cls.hasMethod("on_start"));

  // ...and none of it ran.
  EXPECT_FALSE(didRun()) << "describing the script executed it";

  // Building an object is what runs it.
  PhObject host;
  auto instance = domain->instantiate("Quiet", &host);
  ASSERT_NE(instance, nullptr);
  EXPECT_TRUE(didRun()) << "instantiating did not run the script";

  std::filesystem::remove(marker);
}

// A new script has to arrive attachable. An empty .py is a valid module that
// declares nothing, so creating one from the asset browser or from Add
// Component would produce a file with no class to attach -- which is what
// "nothing gets added" looked like.
TEST_F(PhantomPythonTest, ANewScriptStartsWithAnAttachableClass) {
  const std::string code =
      scriptingServer->getSourceTemplate("python", "New Script", "");
  ASSERT_FALSE(code.empty()) << "a new Python script would be an empty file";

  auto domain = scriptingServer->domain("python");
  ASSERT_NE(domain, nullptr);

  PhScriptModuleSource source;
  source.id = "new_script_template";
  source.code = code;

  const PhScriptModuleResult loaded = domain->loadModule(source);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;
  ASSERT_EQ(loaded.classes.size(), 1u) << code;

  // Named for the asset, made into an identifier, and hosted by a component.
  // Asking for no base in particular gets the conventional one.
  EXPECT_EQ(loaded.classes.front().name, "NewScript");
  EXPECT_EQ(loaded.classes.front().baseTypeName, "Component3d");
}

// Every base a script may extend, not just the one the template used to
// hardcode.
//
// A script extending LayerComponent or GraphNode was writable by hand, but
// nothing could produce one: the template said PhComponent3d whatever you were
// making. This is the test that would have caught that, and it grows by itself
// when a type is marked scriptable.
TEST_F(PhantomPythonTest, ANewScriptCanStartFromAnyScriptableBase) {
  const std::vector<std::string> bases = PhScriptType::allowedBaseTypes();
  ASSERT_FALSE(bases.empty());
  // The ones the engine ships. Named so that losing one is a failure here
  // rather than a quietly shorter loop.
  for (const char *shipped : {"LayerComponent", "Component3d", "GraphNode",
                              "AsyncGraphNode", "Layer", "Node3d"})
    EXPECT_NE(std::ranges::find(bases, shipped), bases.end()) << shipped;

  auto domain = scriptingServer->domain("python");
  ASSERT_NE(domain, nullptr);

  for (const std::string &base : bases) {
    const std::string code =
        scriptingServer->getSourceTemplate("python", "New Script", base);
    ASSERT_FALSE(code.empty()) << base;

    PhScriptModuleSource source;
    source.id = "new_script_template_" + base;
    source.code = code;

    const PhScriptModuleResult loaded = domain->loadModule(source);
    ASSERT_TRUE(loaded.success) << base << ": " << loaded.diagnostic;
    ASSERT_EQ(loaded.classes.size(), 1u) << code;
    EXPECT_EQ(loaded.classes.front().baseTypeName, base) << code;

    // A member of each kind the base can have. The export is written *with
    // hints*, so the panel shows a 0..1 slider and the author can see where
    // that came from; a graph node also gets pins, which are a different thing
    // -- a value passing through rather than state the scene saves.
    const PhScriptProperty *speed =
        loaded.classes.front().findProperty("speed");
    ASSERT_NE(speed, nullptr) << code;
    EXPECT_DOUBLE_EQ(speed->defaultValue.toDouble(), 1.0) << code;

    std::map<std::string, PhVariant> hints(speed->metadata.begin(),
                                           speed->metadata.end());
    EXPECT_DOUBLE_EQ(hints["min"].toDouble(), 0.0) << code;
    EXPECT_DOUBLE_EQ(hints["max"].toDouble(), 1.0) << code;
    EXPECT_EQ(hints["widget"].toString(), "slider") << code;

    // Pins for the whole graph-node family, not one name: an async node is a
    // node, and its script declares its pins the same way.
    PhTypeInfo *graphNode = PhTypeRegistry::findType("GraphNode");
    PhTypeInfo *baseType = PhTypeRegistry::findType(base);
    if (baseType && baseType->isDerivedFrom(graphNode)) {
      ASSERT_EQ(loaded.classes.front().ports.size(), 2u) << code;
      EXPECT_FALSE(loaded.classes.front().ports.front().output) << code;
      EXPECT_TRUE(loaded.classes.front().ports.back().output) << code;
    } else {
      EXPECT_TRUE(loaded.classes.front().ports.empty()) << code;
    }

    // And the skeleton is the hooks that base actually offers, so the author
    // starts with the methods that will run and no others.
    //
    // Spelled the way Python spells them, which is the way the binding looks
    // them up: a template writing `def onUpdate` compiles and loads and defines
    // a class, and the method simply never runs.
    for (const PhScriptHookInfo &hook : PhScriptType::hooksFor(base)) {
      const std::string method =
          PhScriptNaming::snakeCase(hook.signature.name());
      EXPECT_NE(code.find("def " + method + "("), std::string::npos)
          << base << " is missing " << method << ":\n"
          << code;

      // Decorated, because the stubs declare the same method on the base and a
      // type checker reports the undecorated one (reportImplicitOverride).
      EXPECT_NE(code.find("@override\n    def " + method + "("),
                std::string::npos)
          << base << " does not mark " << method << " as an override:\n"
          << code;

      // And annotated, down to the return type: an unannotated parameter is
      // reported too (reportMissingParameterType), and the annotations have to
      // be the ones the stubs use or the checker reports the mismatch instead.
      for (const PhParameterInfo &parameter : hook.signature.parameters()) {
        if (parameter.name().empty())
          continue;
        const std::string annotated =
            PhScriptNaming::snakeCase(parameter.name()) + ": " +
            PhScriptStubGenerator::pythonAnnotation(parameter.type());
        EXPECT_NE(code.find(annotated), std::string::npos)
            << base << " does not annotate " << annotated << ":\n"
            << code;
      }
      EXPECT_NE(code.find(") -> " +
                          PhScriptStubGenerator::pythonReturnAnnotation(
                              hook.signature) +
                          ":"),
                std::string::npos)
          << base << " does not annotate what " << method << " returns:\n"
          << code;
    }

    // The parameters are named too. `def on_update(self, arg0)` is what a hook
    // that carried a stale copy of its signature produced.
    if (code.find("def on_update(") != std::string::npos)
      EXPECT_NE(code.find("def on_update(self, delta_time: float) -> None:"),
                std::string::npos)
          << base << ":\n"
          << code;
  }
}

// A leading underscore is Python for "mine", and it is how a script keeps state
// out of the panel. Saying export() outright beats it: a member the author
// asked for by name is not one to skip because of how it is spelled.
TEST_F(PhantomPythonTest,
       AnUnderscoreKeepsAMemberPrivateUnlessItSaysOtherwise) {
  auto domain = scriptingServer->domain("python");
  ASSERT_NE(domain, nullptr);

  PhScriptModuleSource source;
  source.id = "private_probe";
  source.code =
      "from PhantomEngine.Scene3d import PhComponent3d\nfrom PhantomEngine "
      "import export\n"
      "\n"
      "class Private(PhComponent3d):\n"
      "    _flag: bool = False\n"
      "    _speed: float = export(1.0, min=0.0)\n"
      "    shown: float = 2.0\n";

  const PhScriptModuleResult loaded = domain->loadModule(source);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;
  ASSERT_EQ(loaded.classes.size(), 1u);
  const PhScriptClass &described = loaded.classes.front();

  EXPECT_EQ(described.findProperty("_flag"), nullptr)
      << "private state reached the panel";
  EXPECT_NE(described.findProperty("shown"), nullptr);

  const PhScriptProperty *asked = described.findProperty("_speed");
  ASSERT_NE(asked, nullptr) << "export() was ignored because of the spelling";
  EXPECT_DOUBLE_EQ(asked->defaultValue.toDouble(), 1.0);

  PhScriptType::undefine("Private");
  domain->unloadModule("private_probe");
}

// An engine value, written as the numbers that make it. Nothing else could say
// which type they are: a list of two floats is a list of two floats, so the
// annotation is what decides -- and the constructor call form says it outright.
TEST_F(PhantomPythonTest, AnAnnotationTurnsLiteralsIntoAnEngineValue) {
  auto domain = scriptingServer->domain("python");
  ASSERT_NE(domain, nullptr);

  PhScriptModuleSource source;
  source.id = "valued_probe";
  source.code = "from PhantomEngine.Scene3d import PhComponent3d\n"
                "from PhantomEngine.Math import PhVector2f, PhVector3f\n"
                "\n"
                "class Valued(PhComponent3d):\n"
                "    vec2: PhVector2f = [1.0, 2.0]\n"
                "    vec3: PhVector3f = (1.0, 2.0, 3.0)\n"
                "    made: PhVector2f = PhVector2f(4.0, 5.0)\n"
                "    plain: float = 1.0\n"
                "    loose = [1.0, 2.0]\n";

  const PhScriptModuleResult loaded = domain->loadModule(source);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;
  ASSERT_EQ(loaded.classes.size(), 1u);
  const PhScriptClass &described = loaded.classes.front();

  const auto valueOf = [&](const char *name, const char *member) {
    const PhScriptProperty *property = described.findProperty(name);
    EXPECT_NE(property, nullptr) << name << " was not described";
    if (!property || !property->type)
      return 0.0;
    void *value = property->defaultValue.objectRef().get();
    return value ? property->type->getPropertyValue(value, member).toDouble()
                 : 0.0;
  };

  ASSERT_NE(described.findProperty("vec2"), nullptr);
  EXPECT_EQ(described.findProperty("vec2")->type,
            PhTypeRegistry::findType("Vector2f"));
  EXPECT_DOUBLE_EQ(valueOf("vec2", "y"), 2.0);
  EXPECT_EQ(described.findProperty("vec3")->type,
            PhTypeRegistry::findType("Vector3f"));
  EXPECT_DOUBLE_EQ(valueOf("vec3", "z"), 3.0);
  // The same thing said the other way.
  EXPECT_DOUBLE_EQ(valueOf("made", "x"), 4.0);

  // A scalar needs no annotation and is unaffected by one.
  const PhScriptProperty *plain = described.findProperty("plain");
  ASSERT_NE(plain, nullptr);
  EXPECT_EQ(plain->type, PhTypeRegistry::getType<double>());

  // ...and numbers nothing names stay ordinary script state.
  EXPECT_EQ(described.findProperty("loose"), nullptr);

  // What the script itself sees is the value, not the list it was written as:
  // `self.vec2.x` has to work before anything has been assigned to it.
  PhComponent3d host;
  auto instance = domain->instantiate("Valued", &host);
  ASSERT_NE(instance, nullptr);
  const PhVariant live = instance->get("vec2");
  ASSERT_TRUE(live.isValid());
  EXPECT_EQ(PhTypeRegistry::findType(&live.typeInfo()),
            PhTypeRegistry::findType("Vector2f"))
      << "the script was left holding the literal";

  PhScriptType::undefine("Valued");
  domain->unloadModule("valued_probe");
}

// What an enum declaration is read as. auto() counts the way Python counts, and
// an enum whose members are not numbers is not offered at all -- the engine
// stores an enum as a number, and a dropdown that could not hold what the
// script says would be worse than none.
TEST_F(PhantomPythonTest, ScriptEnumsAreReadTheWayPythonReadsThem) {
  auto domain = scriptingServer->domain("python");
  ASSERT_NE(domain, nullptr);

  PhScriptModuleSource source;
  source.id = "enum_probe";
  source.code = "from enum import Enum, IntEnum, auto\n"
                "from PhantomEngine.Scene3d import PhComponent3d\n"
                "\n"
                "class Step(Enum):\n"
                "    FIRST = auto()\n"
                "    SECOND = auto()\n"
                "    TENTH = 10\n"
                "    ELEVENTH = auto()\n"
                "\n"
                "class Level(IntEnum):\n"
                "    LOW = 0\n"
                "    HIGH = 1\n"
                "\n"
                "class Label(Enum):\n"
                "    RED = \"red\"\n"
                "\n"
                "class Probe(PhComponent3d):\n"
                "    step: Step = Step.TENTH\n"
                "    level = Level.HIGH\n"
                "    label: Label = Label.RED\n";

  const PhScriptModuleResult loaded = domain->loadModule(source);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;

  ASSERT_EQ(loaded.enums.size(), 2u) << "a string-valued enum was offered";
  const auto enumNamed = [&loaded](const std::string &name) {
    return std::ranges::find(loaded.enums, name, &PhScriptEnum::name);
  };
  const auto step = enumNamed("Step");
  ASSERT_NE(step, loaded.enums.end());
  EXPECT_EQ(step->values,
            (std::vector<std::pair<std::string, int64_t>>{
                {"FIRST", 1}, {"SECOND", 2}, {"TENTH", 10}, {"ELEVENTH", 11}}));
  EXPECT_NE(enumNamed("Level"), loaded.enums.end());
  EXPECT_EQ(enumNamed("Label"), loaded.enums.end());

  ASSERT_EQ(loaded.classes.size(), 1u) << "an enum was described as a class";
  const PhScriptClass &described = loaded.classes.front();

  const auto enumOf = [&described](const char *name) {
    const PhScriptProperty *property = described.findProperty(name);
    return property ? property->typeName : std::string("<missing>");
  };
  EXPECT_EQ(enumOf("step"), "Step");
  EXPECT_EQ(described.findProperty("step")->defaultValue.toInt64(), 10);
  // The value names its enum outright, so an annotation is not needed to say
  // which one it is.
  EXPECT_EQ(enumOf("level"), "Level");
  // ...and one the engine cannot store stays ordinary script state.
  EXPECT_EQ(described.findProperty("label"), nullptr);

  domain->unloadModule("enum_probe");
}

// An enum's name is how it is saved and how the panel looks its choices up, so
// two scripts cannot both own one -- the same rule a script class lives by.
//
// What matters is what happens to the loser: its member must stop naming the
// enum, or the row would quietly offer the *other* script's choices, which is
// the one outcome nobody could debug from what they see.
TEST_F(PhantomPythonTest, AnEnumNameCanOnlyMeanOneThing) {
  const auto declare = [](const char *values) {
    return std::string("from enum import Enum\n"
                       "from PhantomEngine.Scene3d import PhComponent3d\n"
                       "\n"
                       "class Weather(Enum):\n") +
           values;
  };

  PhScriptModuleSource first;
  first.id = "enum_owner";
  first.code = declare("    RAIN = 1\n"
                       "    SUN = 2\n"
                       "\n"
                       "class Forecast(PhComponent3d):\n"
                       "    today: Weather = Weather.SUN\n");
  ASSERT_TRUE(scriptingServer->loadModule("python", first).success);

  PhScriptModuleSource second;
  second.id = "enum_clash";
  second.code = declare("    WET = 1\n"
                        "    DRY = 2\n"
                        "\n"
                        "class Almanac(PhComponent3d):\n"
                        "    today: Weather = Weather.DRY\n");
  ASSERT_TRUE(scriptingServer->loadModule("python", second).success);

  // The first declaration keeps the name.
  PhEnumInfo *declared = PhTypeRegistry::findEnumInfo("Weather");
  ASSERT_NE(declared, nullptr);
  EXPECT_EQ(declared->toString(1), "RAIN");

  PhTypeInfo *forecast = PhTypeRegistry::findType("Forecast");
  ASSERT_NE(forecast, nullptr);
  ASSERT_NE(forecast->findProperty("today"), nullptr);
  EXPECT_EQ(forecast->findProperty("today")->enumInfo(), declared);

  // ...and the second one's member is a plain number rather than a dropdown
  // showing somebody else's names.
  PhTypeInfo *almanac = PhTypeRegistry::findType("Almanac");
  ASSERT_NE(almanac, nullptr);
  const PhPropertyInfo *clashing = almanac->findProperty("today");
  ASSERT_NE(clashing, nullptr);
  EXPECT_EQ(clashing->enumInfo(), nullptr);

  scriptingServer->unloadModule("python", "enum_clash");
  scriptingServer->unloadModule("python", "enum_owner");
}

// A reference, written the way Python writes "nothing yet". There is nothing to
// build from None: what the member holds is whatever the editor points it at,
// and the annotation is what says which picker that is.
TEST_F(PhantomPythonTest, ANoneAnnotatedWithAnEngineTypeIsAReference) {
  PhScriptModuleSource source;
  source.id = "reference_probe";
  source.code = "from PhantomEngine.Scene3d import PhComponent3d\n"
                "from PhantomEngine.Core import PhObject\n"
                "from PhantomEngine.Resource import PhResource\n"
                "from typing import Optional\n"
                "\n"
                "class Referring(PhComponent3d):\n"
                // The form a type checker asks for: a member the editor fills
                // in is empty until it does, and Python has to be told so.
                "    obj: PhObject | None = None\n"
                "    resource: Optional[PhResource] = None\n"
                "    nothing = None\n";

  // Through the server: registering the class as a type is what turns a
  // described member into the property this test is about.
  const PhScriptModuleResult loaded =
      scriptingServer->loadModule("python", source);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;
  ASSERT_EQ(loaded.classes.size(), 1u);

  PhTypeInfo *type = PhTypeRegistry::findType("Referring");
  ASSERT_NE(type, nullptr);

  // An object reference is kept as an id, and says so; that is what gives the
  // row a scene-object picker.
  const PhPropertyInfo *object = type->findProperty("obj");
  ASSERT_NE(object, nullptr) << "the reference was not described";
  EXPECT_EQ(object->refType(), PhTypeRegistry::getType<PhObject>());

  // A resource is a reference the engine already has a form for: the resource
  // itself, picked from the assets.
  const PhPropertyInfo *resource = type->findProperty("resource");
  ASSERT_NE(resource, nullptr);
  EXPECT_EQ(resource->refType(), PhTypeRegistry::findType("Resource"));

  // ...and a None that names no type is ordinary script state.
  EXPECT_EQ(type->findProperty("nothing"), nullptr);

  PhScriptType::undefine("Referring");
  scriptingServer->unloadModule("python", "reference_probe");
}

// A method says as much as its annotations and its docstring do: what MCP and
// another script read before calling it.
TEST_F(PhantomPythonTest, AMethodSaysWhatItsAnnotationsSay) {
  PhScriptModuleSource source;
  source.id = "signature_probe";
  source.code =
      "from enum import Enum\n"
      "from PhantomEngine.Math import PhVector2f\n"
      "from PhantomEngine.Scene3d import PhComponent3d, PhNode3d\n"
      "\n"
      "class ProbeMood(Enum):\n"
      "    CALM = 1\n"
      "    WILD = 2\n"
      "\n"
      "class Signed(PhComponent3d):\n"
      "    \"\"\"Walks about.\"\"\"\n"
      "\n"
      "    def advance(self, distance: float, target: PhNode3d | None, loose,\n"
      "                either: int | str, marks: list[float], speed: float = "
      "2,\n"
      "                mood: ProbeMood = ProbeMood.WILD,\n"
      "                at=PhVector2f(1.0, 2.0)) -> ProbeMood:\n"
      "        \"\"\"Moves it on.\n"
      "\n"
      "        A step at a time.\n"
      "        \"\"\"\n"
      "        return mood if isinstance(mood, ProbeMood) else None\n"
      "\n"
      "    def stop(self) -> None:\n"
      "        pass\n"
      "\n"
      "    def timed(self, now=len('never')):\n"
      "        pass\n"
      "\n"
      "    @staticmethod\n"
      "    def twice(value: int) -> int:\n"
      "        return value * 2\n"
      "\n"
      "    @property\n"
      "    def pace(self) -> float:\n"
      "        return 1.0\n";
  const PhScriptModuleResult loaded =
      scriptingServer->loadModule("python", source);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;

  PhTypeInfo *type = PhTypeRegistry::findType("Signed");
  ASSERT_NE(type, nullptr);
  EXPECT_EQ(type->meta(PhMeta::Description), "Walks about.");
  PhTypeInfo *mood = PhTypeRegistry::findType("ProbeMood");
  ASSERT_NE(mood, nullptr);

  const PhMethodInfo *advance = type->findMethod("advance");
  ASSERT_NE(advance, nullptr);
  EXPECT_EQ(advance->meta(PhMeta::Description),
            "Moves it on.\n\nA step at a time.");
  EXPECT_EQ(advance->returnType(), mood);
  const std::vector<PhParameterInfo> &parameters = advance->parameters();
  ASSERT_EQ(parameters.size(), 8u);
  EXPECT_EQ(parameters[0].name(), "distance");
  EXPECT_EQ(parameters[0].type(), PhTypeRegistry::getType<double>());
  EXPECT_EQ(parameters[1].type(), PhTypeRegistry::findType("Node3d"));
  EXPECT_EQ(parameters[2].type(), nullptr);
  EXPECT_EQ(parameters[3].type(), nullptr) << "there is no one type to say";
  EXPECT_EQ(parameters[4].meta(PhMeta::ElementType), "double");
  EXPECT_FALSE(parameters[4].hasDefaultValue());
  EXPECT_TRUE(parameters[5].defaultValue().isReal());
  EXPECT_EQ(parameters[6].type(), mood);
  EXPECT_EQ(parameters[6].defaultValue().toInt64(), 2);
  EXPECT_EQ(parameters[7].type(), PhTypeRegistry::findType("Vector2f"));
  EXPECT_TRUE(parameters[7].hasDefaultValue());

  ASSERT_NE(type->findMethod("stop")->returnTypeId(), nullptr);
  EXPECT_EQ(*type->findMethod("stop")->returnTypeId(), typeid(void));
  // Not read by running it.
  EXPECT_FALSE(type->findMethod("timed")->parameters().at(0).hasDefaultValue());
  ASSERT_EQ(type->findMethod("twice")->parameters().size(), 1u);
  EXPECT_EQ(type->findMethod("pace"), nullptr) << "a property is not called";

  // An enum arrives as the member the annotation asks for, and leaves as the
  // number the engine holds.
  PhComponent3d host;
  auto instance =
      scriptingServer->domain("python")->instantiate("Signed", &host);
  ASSERT_NE(instance, nullptr);
  const std::vector<PhVariant> arguments{
      PhVariant(1.0), PhVariant(),    PhVariant(),          PhVariant(),
      PhVariant(),    PhVariant(1.0), PhVariant(int64_t(1))};
  EXPECT_EQ(instance->call("advance", arguments).toInt64(), 1);
  instance.reset();

  PhScriptType::undefine("Signed");
  scriptingServer->unloadModule("python", "signature_probe");
}

// What comes on a wire of channels: a dict, in the order they are in.
TEST_F(PhantomPythonTest, ChannelsArriveAsADict) {
  PhScriptModuleSource source;
  source.id = "channels_probe";
  source.code = "from PhantomEngine.Scene3d import PhComponent3d\n"
                "\n"
                "class Mixer(PhComponent3d):\n"
                "    def told(self, faders: object) -> str:\n"
                "        return ' '.join(f'{k}={v}' for k, v in "
                "faders.items())\n";
  const PhScriptModuleResult loaded =
      scriptingServer->loadModule("python", source);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;
  PhComponent3d host;
  auto instance =
      scriptingServer->domain("python")->instantiate("Mixer", &host);
  ASSERT_NE(instance, nullptr);
  const std::vector<PhVariant> arguments{PhVariant(
      std::make_shared<PhChannels>(std::make_shared<const PhChannels::Names>(
                                       PhChannels::Names{"low", "high"}),
                                   std::vector<double>{0.5, 2.0}))};
  EXPECT_EQ(instance->call("told", arguments).toString(), "low=0.5 high=2.0");
  instance.reset();
  PhScriptType::undefine("Mixer");
  scriptingServer->unloadModule("python", "channels_probe");
}

// Containers, annotated the way Python annotates them. What a container holds
// cannot be read off the literal -- [] is [] and [1.0] could be anything -- so
// the annotation is the only thing that can say, and it travels beside the
// value as the element type exactly as it does from C#.
TEST_F(PhantomPythonTest, ContainerAnnotationsDescribeWhatTheyHold) {
  PhScriptModuleSource source;
  source.id = "container_probe";
  source.code = "from PhantomEngine.Scene3d import PhComponent3d\n"
                "from PhantomEngine.Core import PhObject\n"
                "from PhantomEngine.Math import PhVector2f\n"
                "\n"
                "class Held(PhComponent3d):\n"
                "    marks: list[float] = [1.5, 2.5]\n"
                "    points: list[PhVector2f] = [[1.0, 2.0]]\n"
                "    built: list[PhVector2f] = [PhVector2f(3.0, 4.0),\n"
                "                               PhVector2f()]\n"
                "    targets: list[PhObject | None] = [None]\n"
                "    places: dict[str, PhObject | None] = {'a': None}\n"
                "    scores: dict[str, float] = {'a': 1.0}\n"
                "    loose = [1.0, 2.0]\n";

  const PhScriptModuleResult loaded =
      scriptingServer->loadModule("python", source);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;

  PhTypeInfo *type = PhTypeRegistry::findType("Held");
  ASSERT_NE(type, nullptr);

  const PhPropertyInfo *marks = type->findProperty("marks");
  ASSERT_NE(marks, nullptr) << "the list was not described";
  EXPECT_TRUE(marks->type()->isContainer());
  EXPECT_EQ(marks->meta(PhMeta::ElementType), "double");

  // The declared values are there, and a list of engine values holds the
  // values rather than the numbers they were written as.
  const PhScriptProperty *described =
      loaded.classes.front().findProperty("points");
  ASSERT_NE(described, nullptr);
  const auto points = described->defaultValue.getAs<std::vector<PhVariant>>();
  ASSERT_NE(points, nullptr);
  ASSERT_EQ(points->size(), 1u);
  PhTypeInfo *vector = PhTypeRegistry::findType("Vector2f");
  ASSERT_NE(vector, nullptr);
  void *first = points->front().objectRef().get();
  ASSERT_NE(first, nullptr);
  EXPECT_DOUBLE_EQ(vector->getPropertyValue(first, "y").toDouble(), 2.0);

  // Elements written as constructor calls are values too, and one with no
  // arguments is the type's own default rather than a member left out.
  const auto constructed = loaded.classes.front()
                               .findProperty("built")
                               ->defaultValue.getAs<std::vector<PhVariant>>();
  ASSERT_NE(constructed, nullptr);
  ASSERT_EQ(constructed->size(), 2u) << "a constructed element was dropped";
  EXPECT_DOUBLE_EQ(
      vector->getPropertyValue(constructed->front().objectRef().get(), "x")
          .toDouble(),
      3.0);

  // A list of references is one, which is what gives the rows a picker. Its
  // elements are ids: a row with nothing picked yet is an empty one, not a
  // null of some other shape the picker could not fill in.
  EXPECT_EQ(type->findProperty("targets")->elementRefType(),
            PhTypeRegistry::findType("Object"));
  const auto references = loaded.classes.front()
                              .findProperty("targets")
                              ->defaultValue.getAs<std::vector<PhVariant>>();
  ASSERT_NE(references, nullptr);
  ASSERT_EQ(references->size(), 1u) << "the declared row was dropped";
  EXPECT_TRUE(references->front().isString());
  EXPECT_TRUE(references->front().toString().empty());

  const auto keyed =
      loaded.classes.front()
          .findProperty("places")
          ->defaultValue.getAs<std::map<std::string, PhVariant>>();
  ASSERT_NE(keyed, nullptr);
  ASSERT_EQ(keyed->size(), 1u) << "the declared entry was dropped";
  EXPECT_TRUE(keyed->at("a").isString());

  // A dictionary says what it maps as well as what it holds.
  const PhPropertyInfo *scores = type->findProperty("scores");
  ASSERT_NE(scores, nullptr);
  EXPECT_EQ(scores->meta(PhMeta::ElementType), "double");
  EXPECT_EQ(scores->meta(PhMeta::KeyType), "string");

  // ...and numbers nothing names stay ordinary script state.
  EXPECT_EQ(type->findProperty("loose"), nullptr);

  PhScriptType::undefine("Held");
  scriptingServer->unloadModule("python", "container_probe");
}

// What the class declares is what a fresh component starts with -- including
// the rows of a reference container, which are there for the editor to fill in.
// And it starts with a copy: the default belongs to the class, and the panel
// edits a container in place.
TEST_F(PhantomPythonTest, DeclaredContainersReachEveryComponentSeparately) {
  auto *resourceServer = PhEngine::instance().findSubsystem<PhResourceServer>();
  ASSERT_NE(resourceServer, nullptr);

  // Asset-backed, because that is the only kind another object can be given:
  // creating the component by name is what a fresh one on a node is.
  resourceServer->destroy("python-declared");
  auto script = resourceServer->create<PhScriptResource>("python-declared");
  ASSERT_TRUE(script);
  script->setLanguage("python");
  script->setText("from PhantomEngine.Scene3d import PhComponent3d\n"
                  "from PhantomEngine.Core import PhObject\n"
                  "\n"
                  "class Declared(PhComponent3d):\n"
                  "    marks: list[float] = [1.5]\n"
                  "    objs: list[PhObject | None] = [None]\n"
                  "    places: dict[str, PhObject | None] = {'a': None}\n");
  ASSERT_FALSE(scriptingServer->classesOfScript(script).empty());

  PhTypeInfo *type = PhTypeRegistry::findType("Declared");
  ASSERT_NE(type, nullptr);

  PhVariant first = type->create();
  PhVariant second = type->create();
  auto *one = static_cast<PhObject *>(first.objectRef().get());
  auto *other = static_cast<PhObject *>(second.objectRef().get());
  ASSERT_NE(one, nullptr);
  ASSERT_NE(other, nullptr);

  // The declared rows are there rather than an empty list.
  const auto rowsOf = [](PhObject *object, const char *name) {
    return object->getProperty(name).getAs<std::vector<PhVariant>>();
  };
  ASSERT_NE(rowsOf(one, "objs"), nullptr);
  EXPECT_EQ(rowsOf(one, "objs")->size(), 1u)
      << "the declared reference row was dropped";
  const auto entries =
      one->getProperty("places").getAs<std::map<std::string, PhVariant>>();
  ASSERT_NE(entries, nullptr);
  EXPECT_EQ(entries->size(), 1u) << "the declared entry was dropped";

  // ...and one component's edits stay its own. The panel writes a whole
  // container back, so what it started from must not be the class's.
  auto edited = std::make_shared<std::vector<PhVariant>>();
  edited->push_back(PhVariant(9.0));
  edited->push_back(PhVariant(8.0));
  ASSERT_TRUE(one->setProperty("marks", PhVariant(edited)));
  ASSERT_NE(rowsOf(other, "marks"), nullptr);
  EXPECT_EQ(rowsOf(other, "marks")->size(), 1u)
      << "a component was edited through another one\'s default";
  EXPECT_DOUBLE_EQ(rowsOf(other, "marks")->front().toDouble(), 1.5);

  PhScriptType::undefine("Declared");
  resourceServer->destroy("python-declared");
}

// Editor hints from a script, the same ones a native property declares with
// .meta(). Read out of the syntax tree, so asking for them still runs nothing.
TEST_F(PhantomPythonTest, ExportedMembersCarryEditorHints) {
  auto domain = scriptingServer->domain("python");
  ASSERT_NE(domain, nullptr);

  PhScriptModuleSource source;
  source.id = "hinted_probe";
  source.code =
      "from PhantomEngine.Scene3d import PhComponent3d\nfrom PhantomEngine "
      "import export\n"
      "\n"
      "class Hinted(PhComponent3d):\n"
      "    speed: float = export(90.0, min=0.0, max=180.0,\n"
      "                          widget='slider', decimals=1)\n"
      "    plain: float = 1.0\n";

  const PhScriptModuleResult loaded = domain->loadModule(source);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;
  ASSERT_EQ(loaded.classes.size(), 1u);

  const PhScriptProperty *speed = loaded.classes.front().findProperty("speed");
  ASSERT_NE(speed, nullptr);
  // export() is the identity on its value, so the default is unaffected.
  EXPECT_DOUBLE_EQ(speed->defaultValue.toDouble(), 90.0);

  std::map<std::string, PhVariant> hints(speed->metadata.begin(),
                                         speed->metadata.end());
  EXPECT_DOUBLE_EQ(hints["min"].toDouble(), 0.0);
  EXPECT_DOUBLE_EQ(hints["max"].toDouble(), 180.0);
  EXPECT_EQ(hints["widget"].toString(), "slider");
  EXPECT_EQ(hints["decimals"].toInteger(), 1);

  // A plain member says nothing extra, and gets nothing extra.
  const PhScriptProperty *plain = loaded.classes.front().findProperty("plain");
  ASSERT_NE(plain, nullptr);
  EXPECT_TRUE(plain->metadata.empty());

  // And the hints reach the reflected property, which is what the panel reads.
  PhScriptType::define(loaded.classes.front());
  PhTypeInfo *type = PhTypeRegistry::findType("Hinted");
  ASSERT_NE(type, nullptr);
  const PhPropertyInfo *reflected = type->findProperty("speed");
  ASSERT_NE(reflected, nullptr);
  EXPECT_DOUBLE_EQ(reflected->meta(PhMeta::Max), 180.0);
  EXPECT_EQ(reflected->meta(PhMeta::Widget), "slider");
  PhScriptType::undefine("Hinted");
}

// The language-server setting arrives with the plugin, exactly as C#'s does.
// Both languages are configured the same way, and neither leaves a field behind
// in a build that cannot run it.
TEST_F(PhantomPythonTest, ContributesItsOwnLanguageServerSetting) {
  auto *settings = PhEngine::instance().findSubsystem<PhSettingsServer>();
  ASSERT_NE(settings, nullptr);

  PhTypeInfo *type = PhTypeRegistry::findType("PythonEditorSettings");
  ASSERT_NE(type, nullptr) << "the plugin's settings type is not registered";
  EXPECT_NE(settings->findSection(type), nullptr)
      << "the section was never discovered after the plugin loaded";

  EXPECT_EQ(PhSettingsServer::domainOf(type), PhSettingsDomain::Editor);
  EXPECT_EQ(PhSettingsServer::scopeOf(type), PhSettingsScope::User);

  const PhPropertyInfo *command = type->findProperty("languageServer");
  ASSERT_NE(command, nullptr);
  EXPECT_EQ(command->meta(PhMeta::ScriptLanguageServer), "python");

  // The engine's own scripting settings keep only what holds for every
  // language: a server named there could never be contributed by a plugin.
  PhTypeInfo *shared = PhTypeRegistry::findType("ScriptEditorSettings");
  if (shared)
    for (size_t i = 0; i < shared->propertyCount(); ++i)
      EXPECT_TRUE(
          shared->getPropertyAt(i)->meta(PhMeta::ScriptLanguageServer).empty())
          << "a language server is still declared outside its plugin: "
          << shared->getPropertyAt(i)->name();
}

// Which Python runs is this machine's to say, and the runtime obeys it too.
TEST_F(PhantomPythonTest, WhichPythonRunsIsAUserSettingTheRuntimeObeys) {
  PhTypeInfo *type = PhTypeRegistry::findType("PythonSettings");
  ASSERT_NE(type, nullptr);
  EXPECT_EQ(PhSettingsServer::domainOf(type), PhSettingsDomain::Runtime);
  EXPECT_EQ(PhSettingsServer::scopeOf(type), PhSettingsScope::User);
  EXPECT_NE(type->findProperty("installation"), nullptr);
}

// Left unset, scripts run in the Python the plugin carries -- not one that
// happens to be installed -- standard library and compiled modules included.
TEST_F(PhantomPythonTest, ScriptsRunInThePythonThePluginCarries) {
  auto *plugins = PhEngine::instance().findSubsystem<PhPluginServer>();
  ASSERT_NE(plugins, nullptr);
  const std::filesystem::path carried =
      PhFilePath::resolve(plugins->bundleDir("Python")) / "runtime" /
      PhPluginManifest::platformTag();
  if (!std::filesystem::is_directory(carried))
    GTEST_SKIP() << "this build carries no Python";

  PhScriptResult prefix =
      scriptingServer->runString("import sys\nsys.base_prefix", "python");
  ASSERT_TRUE(prefix.success) << prefix.diagnostic;
  std::error_code error;
  EXPECT_TRUE(std::filesystem::equivalent(
      PhFilePath::fromUtf8(prefix.value.toString()), carried, error))
      << prefix.value.toString() << " is not " << PhFilePath::toUtf8(carried);

  PhScriptResult modules = scriptingServer->runString(
      "import ctypes, decimal, sqlite3, ssl\nssl.OPENSSL_VERSION", "python");
  ASSERT_TRUE(modules.success) << modules.diagnostic;
  EXPECT_NE(modules.value.toString().find("OpenSSL"), std::string::npos);
}

// A project lists the packages its scripts import; the Python the plugin
// carries locks them beside the project and installs them into it, where an
// export picks them up.
TEST_F(PhantomPythonTest, AProjectsPackagesAreInstalledIntoTheProject) {
  namespace fs = std::filesystem;
  auto *plugins = PhEngine::instance().findSubsystem<PhPluginServer>();
  ASSERT_NE(plugins, nullptr);
  if (!fs::is_directory(PhFilePath::resolve(plugins->bundleDir("Python")) /
                        "runtime" / PhPluginManifest::platformTag()))
    GTEST_SKIP() << "this build carries no Python, so no pip to run";
  auto &packages = PhEngine::instance().getSubsystem<PhScriptPackageServer>();
  const auto languages = packages.languages();
  ASSERT_NE(std::ranges::find(languages, "python"), languages.end());

  const fs::path project =
      fs::temp_directory_path() / "PhantomPythonPackagesTest";
  fs::remove_all(project);
  fs::create_directories(project);
  const fs::path before = PhFilePath::projectRoot();
  PhFilePath::setProjectRoot(project);

  // A wheel of its own, so that no package index is needed.
  const fs::path wheel = project / "phprobe-1.0-py3-none-any.whl";
  PhScriptContext context;
  context.setValue("wheel", PhVariant(PhFilePath::toUtf8(wheel)));
  PhScriptResult made =
      scriptingServer->runStringWithContext(R"PY(
import base64, hashlib, zipfile
files = {
    "phprobe/__init__.py": "VALUE = 42\n",
    "phprobe-1.0.dist-info/METADATA":
        "Metadata-Version: 2.1\nName: phprobe\nVersion: 1.0\n",
    "phprobe-1.0.dist-info/WHEEL":
        "Wheel-Version: 1.0\nGenerator: test\nRoot-Is-Purelib: true\n"
        "Tag: py3-none-any\n",
}
record = ""
for name, text in files.items():
    digest = base64.urlsafe_b64encode(
        hashlib.sha256(text.encode()).digest()).rstrip(b"=").decode()
    record += f"{name},sha256={digest},{len(text.encode())}\n"
files["phprobe-1.0.dist-info/RECORD"] = \
    record + "phprobe-1.0.dist-info/RECORD,,\n"
with zipfile.ZipFile(wheel, "w") as z:
    for name, text in files.items():
        z.writestr(name, text)
)PY",
                                            "python", context);
  ASSERT_TRUE(made.success) << made.error << made.diagnostic;

  // Listed with the file as its source: nothing asks an index.
  auto &settings = PhEngine::instance().getSubsystem<PhSettingsServer>();
  ASSERT_TRUE(settings.setValue(
      PhTypeRegistry::findType("PythonPackageSettings"), "packages",
      PhVariant(std::make_shared<std::vector<PhScriptPackage>>(
          std::vector<PhScriptPackage>{
              {.name = "phprobe", .source = wheel.filename().string()}}))));
  ASSERT_EQ(packages.packages("python").size(), 1u);

  // pip runs on the server's thread.
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::minutes(2);
  while (packages.busy() && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  const PhScriptPackageStatus status = packages.status("python");
  ASSERT_EQ(status.state, PhScriptPackageState::Ready)
      << status.diagnostic.message << "\n"
      << status.output;
  ASSERT_EQ(status.locked.size(), 1u);
  // A file given as the source has no version in the lock (PEP 751).
  EXPECT_EQ(status.locked[0].name, "phprobe");

  PhScriptResult imported = scriptingServer->runString(
      "import importlib\nimportlib.import_module('phprobe').VALUE", "python");
  ASSERT_TRUE(imported.success) << imported.error << imported.diagnostic;
  EXPECT_EQ(imported.value.toInteger(), 42);
  const fs::path folder =
      project / ".phantom" / "python" / PhPluginManifest::platformTag();
  const fs::path lock =
      project / ("pylock." + PhPluginManifest::platformTag() + ".toml");
  EXPECT_TRUE(fs::exists(folder / "phprobe" / "__init__.py"));
  EXPECT_TRUE(fs::exists(lock));

  // Off the list, it goes: the folder, its lock, and its place on sys.path.
  ASSERT_TRUE(packages.remove("python", "phprobe"));
  while (packages.busy() && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
  EXPECT_FALSE(fs::exists(folder));
  EXPECT_FALSE(fs::exists(lock));
  PhScriptResult path = scriptingServer->runString(
      "import sys\nany('PhantomPythonPackagesTest' in p for p in sys.path)",
      "python");
  ASSERT_TRUE(path.success) << path.diagnostic;
  EXPECT_FALSE(path.value.toBool());

  PhFilePath::setProjectRoot(before);
  std::error_code error;
  fs::remove_all(project, error);
}

// A company's index that takes a password: the project names it and the
// secret's name, this machine has the secret. pip gets it in its environment
// only, and the lock, which is committed, never holds it.
TEST_F(PhantomPythonTest, PackagesComeFromAnIndexThatTakesASecret) {
  namespace fs = std::filesystem;
  auto *plugins = PhEngine::instance().findSubsystem<PhPluginServer>();
  ASSERT_NE(plugins, nullptr);
  if (!fs::is_directory(PhFilePath::resolve(plugins->bundleDir("Python")) /
                        "runtime" / PhPluginManifest::platformTag()))
    GTEST_SKIP() << "this build carries no Python, so no pip to run";
  auto &packages = PhEngine::instance().getSubsystem<PhScriptPackageServer>();
  auto &settings = PhEngine::instance().getSubsystem<PhSettingsServer>();

  const fs::path project =
      fs::temp_directory_path() / "PhantomPythonCompanyIndexTest";
  fs::remove_all(project);
  fs::create_directories(project);
  const fs::path before = PhFilePath::projectRoot();
  PhFilePath::setProjectRoot(project);

  const fs::path wheel = project / "phcompany-1.0-py3-none-any.whl";
  PhScriptContext context;
  context.setValue("wheel", PhVariant(PhFilePath::toUtf8(wheel)));
  PhScriptResult made =
      scriptingServer->runStringWithContext(R"PY(
import base64, hashlib, zipfile
files = {
    "phcompany/__init__.py": "VALUE = 7\n",
    "phcompany-1.0.dist-info/METADATA":
        "Metadata-Version: 2.1\nName: phcompany\nVersion: 1.0\n",
    "phcompany-1.0.dist-info/WHEEL":
        "Wheel-Version: 1.0\nGenerator: test\nRoot-Is-Purelib: true\n"
        "Tag: py3-none-any\n",
}
record = ""
for name, text in files.items():
    digest = base64.urlsafe_b64encode(
        hashlib.sha256(text.encode()).digest()).rstrip(b"=").decode()
    record += f"{name},sha256={digest},{len(text.encode())}\n"
files["phcompany-1.0.dist-info/RECORD"] = \
    record + "phcompany-1.0.dist-info/RECORD,,\n"
with zipfile.ZipFile(wheel, "w") as z:
    for name, text in files.items():
        z.writestr(name, text)
)PY",
                                            "python", context);
  ASSERT_TRUE(made.success) << made.error << made.diagnostic;
  std::string bytes;
  {
    std::ifstream in(wheel, std::ios::binary);
    bytes.assign(std::istreambuf_iterator<char>(in), {});
  }
  fs::remove(wheel);

  // The index: a simple index (PEP 503) and its file, both behind Basic
  // auth, the file outside the index's path as a real index serves them.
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
  server.get("/simple/phcompany/", [&](const PhHttpServer::Request &request,
                                       PhHttpServer::Reply &reply) {
    if (allowed(request, reply))
      reply.set(200,
                "<html><body><a href=\"/files/phcompany-1.0-py3-none-any.whl"
                "#sha256=" +
                    phHexEncode(phSha256(bytes)) +
                    "\">phcompany-1.0-py3-none-any.whl</a></body></html>",
                "text/html");
  });
  server.get(
      "/files/phcompany-1.0-py3-none-any.whl",
      [&](const PhHttpServer::Request &request, PhHttpServer::Reply &reply) {
        if (allowed(request, reply))
          reply.set(200, bytes, "application/octet-stream");
      });
  ASSERT_TRUE(server.start(PhEndpoint(PhIpAddress::loopback(), 0)));
  const std::string url =
      "http://127.0.0.1:" + std::to_string(server.port()) + "/simple";

  const auto settle = [&] {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::minutes(2);
    std::this_thread::sleep_for(std::chrono::milliseconds(50));
    while (packages.busy() && std::chrono::steady_clock::now() < deadline)
      std::this_thread::sleep_for(std::chrono::milliseconds(100));
  };
  PhTypeInfo *section = PhTypeRegistry::findType("PythonPackageSettings");
  // In PyPI's place: nothing asks the internet.
  ASSERT_TRUE(settings.setValue(
      section, "indexes",
      PhVariant(std::make_shared<std::vector<PhScriptPackageIndex>>(
          std::vector<PhScriptPackageIndex>{{.name = "company",
                                             .url = url,
                                             .credential = "company-pypi",
                                             .replacesDefault = true}}))));

  // No secret on this machine: nothing is fetched, and it says which.
  ASSERT_TRUE(settings.setValue(
      section, "packages",
      PhVariant(std::make_shared<std::vector<PhScriptPackage>>(
          std::vector<PhScriptPackage>{{.name = "phcompany"}}))));
  settle();
  PhScriptPackageStatus status = packages.status("python");
  EXPECT_EQ(status.state, PhScriptPackageState::Failed);
  EXPECT_NE(status.diagnostic.message.find("company-pypi"), std::string::npos)
      << status.diagnostic.message;

  PhSettingsServer::section<PhCredentialSettings>()->secrets["company-pypi"] =
      "me:s3cret";
  packages.sync("python");
  settle();
  status = packages.status("python");
  ASSERT_EQ(status.state, PhScriptPackageState::Ready)
      << status.diagnostic.message << "\n"
      << status.output;
  EXPECT_GE(served.load(), 2) << "the index and the file, both with the secret";

  PhScriptResult imported = scriptingServer->runString(
      "import importlib\nimportlib.import_module('phcompany').VALUE", "python");
  ASSERT_TRUE(imported.success) << imported.error << imported.diagnostic;
  EXPECT_EQ(imported.value.toInteger(), 7);

  std::string lock;
  {
    std::ifstream in(project /
                     ("pylock." + PhPluginManifest::platformTag() + ".toml"));
    lock.assign(std::istreambuf_iterator<char>(in), {});
  }
  EXPECT_NE(lock.find("127.0.0.1"), std::string::npos) << lock;
  EXPECT_EQ(lock.find("s3cret"), std::string::npos) << lock;
  EXPECT_EQ(lock.find("me:"), std::string::npos) << lock;

  ASSERT_TRUE(settings.setValue(
      section, "packages",
      PhVariant(std::make_shared<std::vector<PhScriptPackage>>())));
  ASSERT_TRUE(settings.setValue(
      section, "indexes",
      PhVariant(std::make_shared<std::vector<PhScriptPackageIndex>>())));
  settle();
  PhSettingsServer::section<PhCredentialSettings>()->secrets.erase(
      "company-pypi");
  server.stop();
  PhFilePath::setProjectRoot(before);
  std::error_code error;
  fs::remove_all(project, error);
}

// A type is reached through the module it belongs to and nowhere else, so a
// script always says where a name comes from -- the same thing
// `using PhantomEngine.Scene3d;` does on the C# side. There is no flat spelling
// to fall back on: two ways to name one class is two things to keep true, and
// the root would collect every type in the engine under one namespace.
TEST_F(PhantomPythonTest, TypesAreReachableThroughTheirModule) {
  const PhScriptResult result = scriptingServer->runString(R"(
import PhantomEngine
from PhantomEngine.Scene3d import PhComponent3d as Qualified
from PhantomEngine.Core import PhObject

assert issubclass(Qualified, PhObject)
assert not hasattr(PhantomEngine, "PhComponent3d"), "still flat at the root"
assert not hasattr(PhantomEngine, "PhObject"), "still flat at the root"
)",
                                                           "python");
  EXPECT_TRUE(result.success) << result.error << result.diagnostic;

  // And a class written the qualified way is hosted like any other.
  auto domain = scriptingServer->domain("python");
  ASSERT_NE(domain, nullptr);
  PhScriptModuleSource source;
  source.id = "qualified_probe";
  source.code = "from PhantomEngine.Scene3d import PhComponent3d\n"
                "\n"
                "class Qualified(PhComponent3d):\n"
                "    speed: float = 1.0\n";
  const PhScriptModuleResult loaded = domain->loadModule(source);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;
  ASSERT_EQ(loaded.classes.size(), 1u);
  EXPECT_EQ(loaded.classes.front().baseTypeName, "Component3d");
}

// print(end="") leaves a line unfinished, and a hook that only ever writes that
// way would otherwise never be heard: the line assembler is still holding it,
// waiting for a newline the next call may never write.
TEST_F(PhantomPythonTest, AnUnfinishedLineIsShownWhenTheCallReturns) {
  auto sink = std::make_shared<PhPythonLogProbe>();
  PhLog::addSink(sink);

  auto domain = scriptingServer->domain("python");
  ASSERT_NE(domain, nullptr);

  PhScriptModuleSource source;
  source.id = "partial_line_probe";
  source.code = "from PhantomEngine.Scene3d import PhComponent3d\n"
                "\n"
                "class Partial(PhComponent3d):\n"
                "    def on_start(self):\n"
                "        print('half a line', end='')\n";

  const PhScriptModuleResult loaded = domain->loadModule(source);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;

  PhObject host;
  auto instance = domain->instantiate("Partial", &host);
  ASSERT_NE(instance, nullptr);
  instance->call("on_start", {});

  EXPECT_TRUE(sink->sawLine("[python] half a line"))
      << "an unterminated write never reached the log";
}

// A script keeps what it is handed for as long as it likes, while the scene
// may delete the object at any time. Kept past its end, the object says it is
// gone -- falsy, and ReferenceError on use -- instead of reaching freed memory.
TEST_F(PhantomPythonTest, AKeptObjectThatWasDestroyedSaysSo) {
  PhScene3d scene;
  PhNode3d *node = scene.rootNode()->createChild("Target");

  PhScriptContext context;
  context.setValue("node", PhVariant(static_cast<PhObject *>(node)));
  PhScriptResult kept =
      scriptingServer->runStringWithContext(R"PY(
import builtins
builtins._phantom_kept = node
assert builtins._phantom_kept
assert builtins._phantom_kept.name == "Target"
)PY",
                                            "python", context);
  ASSERT_TRUE(kept.success) << kept.diagnostic;

  scene.rootNode()->takeChild(node);

  PhScriptResult gone = scriptingServer->runString(R"PY(
import builtins
kept = builtins._phantom_kept
assert not kept
assert "destroyed" in repr(kept)
try:
    kept.name
    raise AssertionError("reading a destroyed object did not raise")
except ReferenceError as error:
    assert "destroyed" in str(error), str(error)
try:
    kept.find_child("Child")
    raise AssertionError("calling on a destroyed object did not raise")
except ReferenceError:
    pass
del builtins._phantom_kept
)PY",
                                                   "python");
  EXPECT_TRUE(gone.success) << gone.diagnostic;
}

TEST_F(PhantomPythonTest, ImportModule) {
  scriptingServer->runString(R"(
import PhantomEngine
print("SUCCESS: PhantomEngine module imported")
)",
                             "python");
}

TEST_F(PhantomPythonTest, RunStringAutoImportsPhEngineModule) {
  PhScriptResult result = scriptingServer->runString(
      "PhantomEngine.has_type('PythonRunner')", "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
  EXPECT_TRUE(result.value.toBool());

  const std::string root = "PhantomEngine.";
  PhScriptCompletionResult completions = scriptingServer->complete(
      root, "python", static_cast<int64_t>(root.size()));
  ASSERT_TRUE(completions.success) << completions.diagnostic;
  EXPECT_TRUE(std::any_of(completions.items.begin(), completions.items.end(),
                          [](const PhScriptCompletion &item) {
                            return item.text.find(
                                       "PhantomEngine.describe_type") !=
                                   std::string::npos;
                          }));
}

// Constants and free functions have no owning class, so before reflection
// modules they could not be exposed to Python at all.
TEST_F(PhantomPythonTest, ModuleConstantsAreExposed) {
  PhScriptResult result =
      scriptingServer->runString("PhantomEngine.Math.PI", "python");
  ASSERT_TRUE(result.success) << result.diagnostic;
  EXPECT_NEAR(result.value.toReal(), 3.14159265358979, 1e-12);
}

TEST_F(PhantomPythonTest, ModuleFreeFunctionsAreCallable) {
  PhScriptResult result = scriptingServer->runString(
      "PhantomEngine.Math.rad2deg(PhantomEngine.Math.PI)", "python");
  ASSERT_TRUE(result.success) << result.diagnostic;
  EXPECT_NEAR(result.value.toReal(), 180.0, 1e-9);
}

TEST_F(PhantomPythonTest, ListsModules) {
  PhScriptResult result = scriptingServer->runString(
      "'Math' in PhantomEngine.list_modules()", "python");
  ASSERT_TRUE(result.success) << result.diagnostic;
  EXPECT_TRUE(result.value.toBool());
}

TEST_F(PhantomPythonTest, ListRegisteredTypes) {
  scriptingServer->runString(R"(
import PhantomEngine
types = [name for name in dir(PhantomEngine) if not name.startswith('_')]
print(f"Found {len(types)} registered types")
for t in types[:10]:
    print(f"  - {t}")
if len(types) > 10:
    print(f"  ... and {len(types) - 10} more")
)",
                             "python");
}

TEST_F(PhantomPythonTest, ReflectionIntrospection) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

types = PhantomEngine.list_types()
assert "PythonRunner" in types
assert PhantomEngine.has_type("PythonRunner")
assert not PhantomEngine.has_type("__missing_type__")
graph_node_types = PhantomEngine.list_types(base="GraphNode", constructible_only=True,
                                       include_abstract=False)
assert "MathNode" in graph_node_types
assert "GraphScene" not in graph_node_types
constructible_types = PhantomEngine.list_types(constructible_only=True,
                                          include_abstract=False)
assert "GraphNode" in constructible_types
assert "Scene" not in constructible_types
non_enum_types = PhantomEngine.list_types(include_enums=False)
assert "SceneState" not in non_enum_types

try:
    PhantomEngine.list_types(base="__missing_type__")
    raise AssertionError("expected unknown base failure")
except RuntimeError as e:
    assert "Base" in str(e)

desc = PhantomEngine.describe_type("PythonRunner")
assert desc["name"] == "PythonRunner"
assert "Reflected Phantom type" in desc["doc"]
assert desc["singleton"] is False
assert desc["container"] is False
assert desc["containerKind"] is None
assert desc["baseTypes"] == desc["bases"]
assert isinstance(desc["metadata"], dict)
assert len(desc["constructors"]) >= 1
assert "PythonRunner(" in desc["constructors"][0]["signature"]
assert desc["constructors"][0]["textSignature"].startswith("(")

properties = {p["name"]: p for p in desc["properties"]}
assert "language" in properties
assert "label" in properties
assert properties["results"]["readOnly"] is True
assert "pythonType" in properties["language"]
assert "Reflected" in properties["language"]["doc"], properties["language"]
assert isinstance(properties["language"]["metadata"], dict)

methods = {m["name"]: m for m in desc["methods"]}
assert "submit" in methods
assert "clear_results" in methods
assert methods["submit"]["static"] is False
assert len(methods["submit"]["parameters"]) == 1
assert methods["submit"]["parameters"][0]["pythonType"] == "str", methods["submit"]
assert "submit(self, code: str)" in methods["submit"]["signature"], methods["submit"]
assert methods["submit"]["textSignature"] == "(self, code)", methods["submit"]
assert "Reflected instance method" in methods["submit"]["doc"], methods["submit"]
assert methods["submit"]["pythonReturnType"] == "ScriptResult", methods["submit"]
assert methods["submit"]["declaringType"] == "PythonRunner"
assert isinstance(methods["submit"]["metadata"], dict)
assert isinstance(methods["submit"]["parameters"][0]["metadata"], dict)

signals = {s["name"]: s for s in desc["signals"]}
assert isinstance(signals, dict)
all_signals = {s["name"]: s for s in desc["allSignals"]}
assert "property_changed" in all_signals
assert all_signals["property_changed"]["declaringType"] == "Object"
assert "PropertyChangeEvent" in all_signals["property_changed"]["eventType"]

all_methods = {m["name"]: m for m in desc["allMethods"]}
assert "submit" in all_methods
assert "is_instance_of" in all_methods
assert all_methods["is_instance_of"]["declaringType"] == "Object"

all_properties = {p["name"]: p for p in desc["allProperties"]}
assert "language" in all_properties
assert "id" in all_properties
assert all_properties["id"]["declaringType"] == "Object"
assert all_properties["id"]["metadata"]["editorVisible"] is False

session = PhantomEngine.Scripting.PhPythonRunner()
session_repr = repr(session)
assert "PythonRunner" in session_repr
assert "id=" in session_repr
assert str(session) == session_repr
session_dir = dir(session)
assert "language" in session_dir
assert "submit" in session_dir
assert "is_instance_of" in session_dir
assert "language" in PhantomEngine.property_names(session)
assert "id" in PhantomEngine.property_names(session)
assert "submit" in PhantomEngine.method_names(session)
assert "is_instance_of" in PhantomEngine.method_names(session)
assert "language" in PhantomEngine.property_names(session)
assert "submit" in PhantomEngine.method_names("PythonRunner")
object_desc = PhantomEngine.describe_object(session)
assert object_desc["name"] == "PythonRunner"
assert object_desc["baseTypes"] == object_desc["bases"]
assert isinstance(object_desc["metadata"], dict)
object_methods = {m["name"]: m for m in object_desc["methods"]}
assert "submit" in object_methods

sequential_desc = PhantomEngine.describe_type(properties["results"]["type"])
assert sequential_desc["container"] is True, sequential_desc
assert sequential_desc["containerKind"] == "sequential", sequential_desc
assert sequential_desc["elementType"] is not None, sequential_desc
assert sequential_desc["pythonElementType"] is not None, sequential_desc
assert "keyType" in sequential_desc
assert "pythonValueType" in sequential_desc

language_property = PhantomEngine.describe_property(session, "language")
assert language_property["name"] == "language"
assert language_property["declaringType"] == "PythonRunner"
assert language_property["readOnly"] is False
assert "pythonType" in language_property
assert "language:" in language_property["doc"]

submit_method = PhantomEngine.describe_method("PythonRunner", "submit")
assert submit_method["name"] == "submit"
assert submit_method["declaringType"] == "PythonRunner"
assert len(submit_method["parameters"]) == 1
assert submit_method["parameters"][0]["name"] == "code"
assert submit_method["signature"] == methods["submit"]["signature"]

base_method = PhantomEngine.describe_method(session, "is_instance_of")
assert base_method["name"] == "is_instance_of"
assert base_method["declaringType"] == "Object"

try:
    PhantomEngine.describe_type("__missing_type__")
    raise AssertionError("expected unknown type failure")
except RuntimeError as e:
    assert "__missing_type__" in str(e)

try:
    PhantomEngine.describe_object(object())
    raise AssertionError("expected non-reflected object failure")
except RuntimeError as e:
    assert "reflected Phantom type" in str(e)

try:
    PhantomEngine.describe_method(session, "__missing_method__")
    raise AssertionError("expected unknown method failure")
except RuntimeError as e:
    assert "__missing_method__" in str(e)
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, ReflectionDocstringsExposeSignatures) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

type_doc = PhantomEngine.Scripting.PhPythonRunner.__doc__
assert "PythonRunner" in type_doc
assert "submit(code:" in type_doc
assert "language:" in type_doc

method_doc = PhantomEngine.Scripting.PhPythonRunner.submit.__doc__
assert "submit(self, code:" in method_doc
assert "Reflected instance method" in method_doc
assert PhantomEngine.Scripting.PhPythonRunner.submit.__text_signature__ == "(self, code)"

property_doc = PhantomEngine.Scripting.PhPythonRunner.language.__doc__
assert "language:" in property_doc
assert "read/write" in property_doc
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, SingletonBehavior) {
  scriptingServer->runString(R"(
import PhantomEngine
engine1 = PhantomEngine.PhEngine()
engine2 = PhantomEngine.PhEngine()
print(f"Singleton check: {engine1 is engine2}")
assert engine1 is engine2, "Singleton failed"
)",
                             "python");
}

TEST_F(PhantomPythonTest, CreateObjectByTypeNameFromPython) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

scene = PhantomEngine.create_object("GraphScene")
assert scene.type_name == "GraphScene", scene.type_name
node = PhantomEngine.create_object("GraphNode", "Generated Node")
assert node.type_name == "GraphNode", node.type_name
assert node.name == "Generated Node", node.name
configured = PhantomEngine.create_object_with_properties("GraphNode", {
    "name": "Configured Node",
    "width": 256.0,
})
assert configured.type_name == "GraphNode", configured.type_name
assert configured.name == "Configured Node", configured.name
assert configured.width == 256.0, configured.width
constructed = PhantomEngine.create_object_with_properties(
    "GraphNode", {"width": 128.0}, "Constructed Node"
)
assert constructed.name == "Constructed Node", constructed.name
assert constructed.width == 128.0, constructed.width

added = scene.graph.create_node("GraphNode")
assert added is not None

try:
    PhantomEngine.create_object("__missing_type__")
    raise AssertionError("expected unknown type failure")
except RuntimeError as e:
    assert "__missing_type__" in str(e)

try:
    PhantomEngine.create_object("Scene")
    raise AssertionError("expected constructor failure")
except RuntimeError as e:
    assert "Scene" in str(e)

try:
    PhantomEngine.create_object_with_properties("GraphNode", {"__missing__": True})
    raise AssertionError("expected property failure")
except RuntimeError as e:
    assert "__missing__" in str(e)
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, BulkPropertyAccessFromPython) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

node = PhantomEngine.Graph.PhGraphNode()
PhantomEngine.set_properties(node, {
    "name": "Bulk Node",
    "width": 320.0,
})
props = PhantomEngine.get_properties(node)
assert props["name"] == "Bulk Node", props
assert props["width"] == 320.0, props
assert props["type_name"] == "GraphNode", props
assert "id" in props
subset = PhantomEngine.get_properties(node, ["name", "width"])
assert subset == {"name": "Bulk Node", "width": 320.0}, subset
tuple_subset = PhantomEngine.get_properties(node, ("name",))
assert tuple_subset == {"name": "Bulk Node"}, tuple_subset

scene = PhantomEngine.SceneGraph.PhGraphScene()
scene_props = PhantomEngine.get_properties(scene)
assert scene_props["loaded"] is False
assert scene_props["scene_state"] == PhantomEngine.Scene.PhSceneState.Stopped

try:
    PhantomEngine.set_properties(scene, {"loaded": True})
    raise AssertionError("expected readonly property failure")
except RuntimeError as e:
    assert "loaded" in str(e)
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, CallMethods) {
  scriptingServer->runString(R"(
import PhantomEngine
engine = PhantomEngine.PhEngine()
methods = [m for m in dir(engine) if not m.startswith('_') and callable(getattr(engine, m))]
print(f"Available methods: {methods}")
assert 'initialize' in methods
assert 'finalize' in methods
)",
                             "python");
}

TEST_F(PhantomPythonTest, ReflectedMethodParametersAcceptEnumStrings) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

probe = PhantomEngine.PhPythonBindingProbe()
type_desc = PhantomEngine.describe_type("PythonBindingProbe")
constructor = next(item for item in type_desc["constructors"]
                   if item["parameters"])
constructor_parameter = constructor["parameters"][0]
assert constructor_parameter["name"] == "mode"
assert constructor_parameter["enumName"] == "PythonBindingProbeMode"
constructed = PhantomEngine.PhPythonBindingProbe("Manual")
assert constructed.mode == PhantomEngine.PhPythonBindingProbeMode.Manual
constructed_kw = PhantomEngine.PhPythonBindingProbe(mode="Auto")
assert constructed_kw.mode == PhantomEngine.PhPythonBindingProbeMode.Auto
created = PhantomEngine.create_object("PythonBindingProbe", "Manual")
assert created.mode == PhantomEngine.PhPythonBindingProbeMode.Manual

method = PhantomEngine.describe_method(probe, "set_mode")
parameter = method["parameters"][0]
assert parameter["name"] == "mode"
assert parameter["enumName"] == "PythonBindingProbeMode"
assert parameter["enumValues"]["Manual"] == PhantomEngine.PhPythonBindingProbeMode.Manual

assert probe.set_mode("Manual") == PhantomEngine.PhPythonBindingProbeMode.Manual
assert probe.mode == PhantomEngine.PhPythonBindingProbeMode.Manual
assert probe.call("set_mode", "Auto") == PhantomEngine.PhPythonBindingProbeMode.Auto
assert probe.mode == PhantomEngine.PhPythonBindingProbeMode.Auto
assert PhantomEngine.call_method(probe, "set_mode", mode="Manual") == PhantomEngine.PhPythonBindingProbeMode.Manual
assert probe.mode == PhantomEngine.PhPythonBindingProbeMode.Manual
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, ReflectedObjectReturnIsWrappedWithoutConstruction) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

date = PhantomEngine.Core.PhDateTime.from_unix_seconds(0)
assert date.__class__.__name__ == "PhDateTime"
assert date.to_iso8601().startswith("1970-")

pool = PhantomEngine.Scripting.PhPythonRunnerPool()
session = pool.create_runner("python-return-wrapper-test")
assert session.__class__.__name__ == "PhPythonRunner"
session.language = "python"
session.label = "wrapped"
same_session = pool.find_runner("python-return-wrapper-test")
assert same_session.__class__.__name__ == "PhPythonRunner"
assert same_session.language == "python"
assert same_session.label == "wrapped"
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, ReflectedMethodsAcceptKeywordArguments) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

pool = PhantomEngine.Scripting.PhPythonRunnerPool()
session = pool.create_runner(id="python-keyword-args-test")
session.language = "python"

entry = session.submit(code="print('keyword args ok')")
assert entry.success
assert "keyword args ok" in entry.output

same = pool.find_runner(id="python-keyword-args-test")
assert same.language == "python"

try:
    session.submit(text="bad")
    raise AssertionError("expected keyword failure")
except RuntimeError as e:
    msg = str(e)
    assert "submit" in msg
    assert "unexpected keyword" in msg
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

// Overloads share one name, so which of them is called is the arguments' to
// say -- as a method and through call() and invoke().
TEST_F(PhantomPythonTest, AnOverloadIsChosenByItsArguments) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine
from PhantomEngine import Core

def red(image):
    return round(image.get_pixel(0, 0).r, 2)

image = Core.PhImage(2, 2, Core.PhPixelFormat.RGBA8)
image.fill(255, 0, 0, 255)
assert red(image) == 1.0, red(image)
image.fill(Core.PhColor(0.0, 1.0, 0.0, 1.0))
assert red(image) == 0.0, red(image)
image.call("fill", 255, 0, 0, 255)
assert red(image) == 1.0, red(image)
image.call("fill", Core.PhColor(0.0, 1.0, 0.0, 1.0))
assert red(image) == 0.0, red(image)

try:
    image.fill(1, 2)
    raise AssertionError("expected an argument count error")
except RuntimeError as e:
    assert "fill" in str(e), str(e)
)PY",
                                                     "python");
  ASSERT_TRUE(result.success) << result.diagnostic;
}

// An image holds pixels; the Codec module reads and writes files of them.
TEST_F(PhantomPythonTest, AnImageIsWrittenAndReadBack) {
  const auto file = std::filesystem::temp_directory_path() /
                    "phantom_python_image_round_trip.png";
  const std::string code = R"PY(
from PhantomEngine import Codec, Core

path = r")PY" + PhFilePath::toUtf8(file) +
                           R"PY("
image = Core.PhImage(3, 2, Core.PhPixelFormat.RGBA8)
image.fill(255, 0, 0, 255)
assert Codec.write_image(path, image)
back = Codec.read_image(path)
assert (back.width, back.height) == (3, 2), (back.width, back.height)
assert round(back.get_pixel(2, 1).r, 2) == 1.0
assert Codec.read_image(path + ".missing") is None
)PY";
  const PhScriptResult result = scriptingServer->runString(code, "python");
  std::filesystem::remove(file);
  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, CheckRegisteredServers) {
  scriptingServer->runString(R"(
import PhantomEngine
servers = ['PhantomEngine', 'ScriptingServer', 'GpuServer',
           'ResourceServer', 'PluginServer']
for name in servers:
    assert hasattr(PhantomEngine, name), f"{name} not found"
    print(f"✓ {name}")
)",
                             "python");
}

TEST_F(PhantomPythonTest, ScriptingServerLanguageLookupIsPythonAccessible) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

scripting = PhantomEngine.PhEngine().get_subsystem("ScriptingServer")
assert scripting is not None
assert scripting.has_language("python")
assert scripting.get_language_for_extension(".py") == "python"
assert scripting.get_language_for_extension("PYW") == "python"
assert scripting.get_language_for_path("/tmp/example.py") == "python"
assert scripting.get_language_for_extension(".missing") == ""
infos = scripting.registered_language_infos()
python_info = next(info for info in infos if info.name == "python")
assert python_info.extension == ".py"

methods = {m["name"]: m for m in PhantomEngine.describe_object(scripting)["methods"]}
assert "get_language_for_extension" in methods
assert "get_language_for_path" in methods
assert "registered_language_infos" in methods
info_desc = PhantomEngine.describe_type("ScriptLanguageInfo")
info_properties = {p["name"] for p in info_desc["properties"]}
assert {"name", "extension"}.issubset(info_properties)
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

// A subsystem asked for by its class rather than by a string. The string is how
// a *reflected* call names a type -- nothing carries a C++ template across the
// boundary -- but a script has the class right there, and saying it that way is
// what lets a checker follow the result.
TEST_F(PhantomPythonTest, ASubsystemCanBeAskedForByItsClass) {
  const PhScriptResult result = scriptingServer->runString(R"PY(
from PhantomEngine import PhEngine
from PhantomEngine.Scene import PhSceneServer

engine = PhEngine()
by_class = engine.get_subsystem(PhSceneServer)
by_name = engine.get_subsystem("SceneServer")
assert by_class is not None
assert type(by_class).__name__ == "PhSceneServer", type(by_class).__name__
# The same subsystem either way.
assert by_class.id == by_name.id
assert engine.get_subsystem(type_name=PhSceneServer).id == by_name.id
)PY",
                                                           "python");
  EXPECT_TRUE(result.success) << result.error << result.diagnostic;
}

// The same rule on a method that is not getSubsystem, and one that takes more
// than the name: nothing about it is particular to the engine singleton.
TEST_F(PhantomPythonTest, AComponentCanBeAskedForByItsClass) {
  const PhScriptResult result = scriptingServer->runString(R"PY(
from PhantomEngine.Scene3d import PhScene3d, PhMeshComponent3d

scene = PhScene3d()
node = scene.create_node("Named")
made = node.create_component(PhMeshComponent3d)
assert type(made).__name__ == "PhMeshComponent3d", type(made).__name__
assert node.find_component(PhMeshComponent3d).id == made.id
# The parameters after the name come along unchanged.
also = node.create_component_with_properties(PhMeshComponent3d, {})
assert type(also).__name__ == "PhMeshComponent3d", type(also).__name__
)PY",
                                                           "python");
  EXPECT_TRUE(result.success) << result.error << result.diagnostic;
}

TEST_F(PhantomPythonTest, EngineGetsSubsystemByTypeName) {
  auto *resourceServer = PhEngine::instance().findSubsystem<PhResourceServer>();
  ASSERT_NE(resourceServer, nullptr);

  const std::string resourceId = "python-subsystem-script-resource";
  resourceServer->destroy(resourceId);
  auto resource = resourceServer->create<PhScriptResource>(resourceId);
  ASSERT_TRUE(resource);
  resource->setLanguage("python");
  resource->setText("print('from resource server')");

  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

engine = PhantomEngine.PhEngine()
subsystems = engine.subsystem_type_names()
assert "ResourceServer" in subsystems
assert "AssetServer" in subsystems
for subsystem_name in subsystems:
    assert engine.get_subsystem(subsystem_name) is not None
assert engine.get_subsystem("__MissingSubsystem") is None

config = engine.config()
assert config.gpu in (PhantomEngine.Core.PhEngineGpu.Required,
                      PhantomEngine.Core.PhEngineGpu.Optional,
                      PhantomEngine.Core.PhEngineGpu.Off)
assert config.scene_threads in (True, False)
assert isinstance(config.disabled_plugins, list)

resource_server = engine.get_subsystem("ResourceServer")
assert resource_server is not None
assert resource_server.type_name == "ResourceServer"
assert resource_server.is_created("python-subsystem-script-resource")

resource = resource_server.find_by_id("python-subsystem-script-resource")
assert resource is not None
assert resource.type_name == "ScriptResource"
assert resource.is_instance_of("ScriptResource")
assert resource.text == "print('from resource server')"
resource.text = "print('updated through subsystem lookup')"
run_result = resource.run()
assert run_result.success, run_result.diagnostic
assert "updated through subsystem lookup" in run_result.output

asset_server = engine.get_subsystem("AssetServer")
assert asset_server is not None
assert "ScriptResource" in asset_server.available_asset_types()

def _phantom_cleanup(*names):
    for name in names:
        globals().pop(name, None)

_phantom_cleanup(
    "engine", "subsystems", "resource_server", "resource", "run_result",
    "asset_server", "_phantom_cleanup")
)PY",
                                                     "python");

  resourceServer->destroy(resourceId);
  ASSERT_TRUE(result.success) << result.diagnostic << "\n" << result.error;
}

TEST_F(PhantomPythonTest, AssetServerSnapshotsArePythonAccessible) {
  auto *assetServer = PhEngine::instance().findSubsystem<PhAssetServer>();
  ASSERT_NE(assetServer, nullptr);

  const auto oldAssetsRoot = PhFilePath::assetsRoot();
  // Canonical, as the server lists its assets: macOS's temp folder is behind a
  // link (/var is /private/var).
  const auto root =
      std::filesystem::canonical(std::filesystem::temp_directory_path()) /
      "PhantomPythonAssetServerTest";
  const auto assets = root / "assets";
  const auto assetPath = assets / "Scripts" / "python_snapshot.asset";

  std::filesystem::remove_all(root);
  std::filesystem::create_directories(assetPath.parent_path());
  PhFilePath::setAssetsRoot(assets);

  ASSERT_TRUE(assetServer->createAsset("ScriptResource",
                                       PhFilePath::toUtf8(assetPath)));
  const PhAsset *created =
      assetServer->findByPath(PhFilePath::toUtf8(assetPath));
  ASSERT_NE(created, nullptr);

  PhScriptContext context;
  context.setValue("assetPath", PhFilePath::toUtf8(assetPath));
  context.setValue("assetId", created->id);

  PhScriptResult result =
      scriptingServer->runStringWithContext(R"PY(
import PhantomEngine

asset_server = PhantomEngine.PhEngine().get_subsystem("AssetServer")
paths = asset_server.asset_paths()
assert assetPath in paths
typed_paths = asset_server.asset_paths_of_type("ScriptResource")
assert assetPath in typed_paths

asset = asset_server.asset_by_path(assetPath)
assert asset.is_valid()
assert asset.id == assetId
assert asset.type == "ScriptResource"
assert asset.mode == PhantomEngine.Asset.PhAssetMode.Copy
assert asset.original_name == "python_snapshot"

asset_from_id = asset_server.asset_by_id(assetId)
assert asset_from_id.is_valid()
assert asset_from_id.source == asset.source

missing = asset_server.asset_by_path(assetPath + ".missing")
assert not missing.is_valid()

def _phantom_cleanup(*names):
    for name in names:
        globals().pop(name, None)

_phantom_cleanup(
    "asset_server", "paths", "typed_paths", "asset", "asset_from_id",
    "missing", "_phantom_cleanup")
)PY",
                                            "python", context);

  assetServer->unloadAsset(PhFilePath::toUtf8(assetPath));
  PhFilePath::setAssetsRoot(oldAssetsRoot);
  std::filesystem::remove_all(root);

  ASSERT_TRUE(result.success) << result.diagnostic << "\n" << result.error;
}

TEST_F(PhantomPythonTest,
       AssetServerCanOpenAndPersistScriptResourceFromPython) {
  auto *assetServer = PhEngine::instance().findSubsystem<PhAssetServer>();
  auto *resourceServer = PhEngine::instance().findSubsystem<PhResourceServer>();
  ASSERT_NE(assetServer, nullptr);
  ASSERT_NE(resourceServer, nullptr);

  const auto oldAssetsRoot = PhFilePath::assetsRoot();
  const auto root = std::filesystem::temp_directory_path() /
                    "PhantomPythonAssetServerOpenTest";
  const auto assets = root / "assets";
  const auto assetPath = assets / "Scripts" / "python_open.asset";

  std::filesystem::remove_all(root);
  std::filesystem::create_directories(assetPath.parent_path());
  PhFilePath::setAssetsRoot(assets);

  ASSERT_TRUE(assetServer->createAsset("ScriptResource",
                                       PhFilePath::toUtf8(assetPath)));
  const PhAsset *created =
      assetServer->findByPath(PhFilePath::toUtf8(assetPath));
  ASSERT_NE(created, nullptr);

  PhScriptContext context;
  context.setValue("assetPath", PhFilePath::toUtf8(assetPath));
  context.setValue("assetId", created->id);

  PhScriptResult result =
      scriptingServer->runStringWithContext(R"PY(
import PhantomEngine

engine = PhantomEngine.PhEngine()
asset_server = engine.get_subsystem("AssetServer")
resource_server = engine.get_subsystem("ResourceServer")

assert asset_server.open_asset(assetPath)
resource = resource_server.find_by_id(assetId)
assert resource is not None
assert resource.type_name == "ScriptResource"
resource.text = "print('persisted from python asset server')"
resource.language = "python"

run_result = resource.run()
assert run_result.success, run_result.diagnostic
assert "persisted from python asset server" in run_result.output

assert resource.save_source()
resource_server.destroy(assetId)
assert not resource_server.is_created(assetId)

assert asset_server.open_asset_by_id(assetId)
reloaded = resource_server.find_by_id(assetId)
assert reloaded is not None
assert reloaded.type_name == "ScriptResource"
assert reloaded.text == "print('persisted from python asset server')"

def _phantom_cleanup(*names):
    for name in names:
        globals().pop(name, None)

_phantom_cleanup(
    "engine", "asset_server", "resource_server", "resource", "run_result",
    "reloaded", "_phantom_cleanup")
)PY",
                                            "python", context);

  resourceServer->destroy(created->id);
  assetServer->unloadAsset(PhFilePath::toUtf8(assetPath));
  PhFilePath::setAssetsRoot(oldAssetsRoot);
  std::filesystem::remove_all(root);

  ASSERT_TRUE(result.success) << result.diagnostic << "\n" << result.error;
}

TEST_F(PhantomPythonTest, RunStringCapturesStdout) {
  PhScriptResult result =
      scriptingServer->runString("print('hello from python')", "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
  EXPECT_NE(result.output.find("hello from python"), std::string::npos);
  EXPECT_FALSE(result.value.isValid());
  EXPECT_TRUE(result.error.empty());
}

TEST_F(PhantomPythonTest, RunStringReturnsLastExpressionResult) {
  PhScriptResult expression = scriptingServer->runString("6 * 7", "python");
  ASSERT_TRUE(expression.success) << expression.diagnostic;
  EXPECT_EQ(expression.value.toInteger(), 42);
  EXPECT_TRUE(expression.output.empty());
  EXPECT_TRUE(expression.error.empty());

  PhScriptResult multiline =
      scriptingServer->runString("__phantom_expression_answer = 40\n"
                                 "__phantom_expression_answer + 2",
                                 "python");
  ASSERT_TRUE(multiline.success) << multiline.diagnostic;
  EXPECT_EQ(multiline.value.toInteger(), 42);

  PhScriptResult explicitResult =
      scriptingServer->runString("result = 5\nresult + 100", "python");
  ASSERT_TRUE(explicitResult.success) << explicitResult.diagnostic;
  EXPECT_EQ(explicitResult.value.toInteger(), 5);

  PhScriptResult noneExpression =
      scriptingServer->runString("print('last expression none')", "python");
  ASSERT_TRUE(noneExpression.success) << noneExpression.diagnostic;
  EXPECT_FALSE(noneExpression.value.isValid());
  EXPECT_NE(noneExpression.output.find("last expression none"),
            std::string::npos);

  PhScriptResult cleanup =
      scriptingServer->runString("globals().pop('__phantom_expression_answer', "
                                 "None)",
                                 "python");
  ASSERT_TRUE(cleanup.success) << cleanup.diagnostic;
}

TEST_F(PhantomPythonTest, RunStringCapturesFailureOutput) {
  PhScriptResult result = scriptingServer->runString(R"(
import sys
print('before failure')
print('warning stream', file=sys.stderr)
raise RuntimeError('boom')
)",
                                                     "python");

  EXPECT_FALSE(result.success);
  EXPECT_NE(result.output.find("before failure"), std::string::npos);
  EXPECT_NE(result.error.find("warning stream"), std::string::npos);
  EXPECT_NE(result.diagnostic.find("boom"), std::string::npos);
}

TEST_F(PhantomPythonTest, AScopeKeepsWhatRanInItAndSharesNothing) {
  auto session = std::make_shared<PhPythonRunner>();

  PhScriptResult entry =
      session->submit("__phantom_scope_value = 6 * 7\n"
                      "result = {'answer': __phantom_scope_value, "
                      "'label': 'scoped'}\n"
                      "print(f'answer {__phantom_scope_value}')");

  ASSERT_TRUE(entry.success) << entry.diagnostic;
  auto value = entry.value.getAs<std::map<std::string, PhVariant>>();
  ASSERT_TRUE(value);
  EXPECT_EQ(value->at("answer").toInteger(), 42);
  EXPECT_EQ(value->at("label").toString(), "scoped");
  EXPECT_NE(entry.output.find("answer 42"), std::string::npos);
  EXPECT_TRUE(entry.error.empty());
  EXPECT_TRUE(entry.diagnostic.empty());

  PhScriptResult second = session->submit("print(__phantom_scope_value)");
  ASSERT_TRUE(second.success) << second.diagnostic;
  EXPECT_FALSE(second.value.isValid());
  EXPECT_NE(second.output.find("42"), std::string::npos);

  PhScriptResult expression = session->submit("__phantom_scope_value + 1");
  ASSERT_TRUE(expression.success) << expression.diagnostic;
  EXPECT_EQ(expression.value.toInteger(), 43);
  EXPECT_TRUE(expression.output.empty());

  PhScriptResult contextual =
      session->submitWithContext("print(label)\nvalue + 1", [&] {
        PhScriptContext context;
        context.setValue("value", int64_t(10));
        context.setValue("label", "contextual");
        return context;
      }());
  ASSERT_TRUE(contextual.success) << contextual.diagnostic;
  EXPECT_EQ(contextual.value.toInteger(), 11);
  EXPECT_NE(contextual.output.find("contextual"), std::string::npos);

  PhScriptResult cleanup = session->submit("assert 'value' not in globals()\n"
                                           "assert 'label' not in globals()\n");
  ASSERT_TRUE(cleanup.success) << cleanup.diagnostic;
  EXPECT_EQ(session->results().size(), 5u);

  auto secondSession = std::make_shared<PhPythonRunner>();

  PhScriptResult isolated = secondSession->submit(R"PY(
try:
    __phantom_scope_value
    result = "leaked"
except NameError:
    result = "isolated"
)PY");
  ASSERT_TRUE(isolated.success) << isolated.diagnostic;
  EXPECT_EQ(isolated.value.toString(), "isolated");

  PhScriptResult stillPresent = session->submit("__phantom_scope_value");
  ASSERT_TRUE(stillPresent.success) << stillPresent.diagnostic;
  EXPECT_EQ(stillPresent.value.toInteger(), 42);

  session.reset();
  auto resetSession = std::make_shared<PhPythonRunner>();
  PhScriptResult resetIsolated = resetSession->submit(R"PY(
try:
    __phantom_scope_value
    result = "leaked"
except NameError:
    result = "reset"
)PY");
  ASSERT_TRUE(resetIsolated.success) << resetIsolated.diagnostic;
  EXPECT_EQ(resetIsolated.value.toString(), "reset");
}

TEST_F(PhantomPythonTest, AScopeHasTheEngineModule) {
  auto session = std::make_shared<PhPythonRunner>();

  PhScriptResult entry =
      session->submit("PhantomEngine.has_type('PythonRunner')");

  ASSERT_TRUE(entry.success) << entry.diagnostic;
  EXPECT_TRUE(entry.value.toBool());

  const std::string code = "PhantomEngine.";
  PhScriptCompletionResult completions =
      session->complete(code, static_cast<int64_t>(code.size()));
  ASSERT_TRUE(completions.success) << completions.diagnostic;
  EXPECT_TRUE(std::any_of(completions.items.begin(), completions.items.end(),
                          [](const PhScriptCompletion &item) {
                            return item.text.find(
                                       "PhantomEngine.describe_type") !=
                                   std::string::npos;
                          }));
}

TEST_F(PhantomPythonTest, AScopeCompletesItsSymbols) {
  auto session = std::make_shared<PhPythonRunner>();

  const std::string code = "PhantomEngine.Scripting.PhPythonRunner.";
  PhScriptCompletionResult completions =
      session->complete(code, static_cast<int64_t>(code.size()));

  ASSERT_TRUE(completions.success) << completions.diagnostic;
  EXPECT_FALSE(completions.items.empty());
  EXPECT_TRUE(std::any_of(completions.items.begin(), completions.items.end(),
                          [](const PhScriptCompletion &item) {
                            return item.text.find("submit") !=
                                   std::string::npos;
                          }));
  auto submitCompletion =
      std::find_if(completions.items.begin(), completions.items.end(),
                   [](const PhScriptCompletion &item) {
                     return item.text.find("submit") != std::string::npos;
                   });
  ASSERT_NE(submitCompletion, completions.items.end());
  EXPECT_NE(submitCompletion->detail.find("submit("), std::string::npos);
  EXPECT_NE(submitCompletion->detail.find("code"), std::string::npos);
  EXPECT_TRUE(std::all_of(completions.items.begin(), completions.items.end(),
                          [&code](const PhScriptCompletion &item) {
                            return item.replacementStart == 0 &&
                                   item.replacementEnd ==
                                       static_cast<int64_t>(code.size());
                          }));

  // The root offers the modules and the free functions -- not the types, which
  // are one level down, where the import that works points.
  const std::string moduleCode = "PhantomEngine.";
  PhScriptCompletionResult moduleCompletions =
      session->complete(moduleCode, static_cast<int64_t>(moduleCode.size()));
  ASSERT_TRUE(moduleCompletions.success) << moduleCompletions.diagnostic;
  auto submoduleCompletion = std::find_if(
      moduleCompletions.items.begin(), moduleCompletions.items.end(),
      [](const PhScriptCompletion &item) {
        return item.text == "PhantomEngine.Scripting";
      });
  ASSERT_NE(submoduleCompletion, moduleCompletions.items.end());
  EXPECT_EQ(submoduleCompletion->kind, "module");
  EXPECT_TRUE(std::none_of(
      moduleCompletions.items.begin(), moduleCompletions.items.end(),
      [](const PhScriptCompletion &item) {
        return item.text.starts_with("PhantomEngine.PhPythonRunner");
      }));

  auto functionCompletion = std::find_if(
      moduleCompletions.items.begin(), moduleCompletions.items.end(),
      [](const PhScriptCompletion &item) {
        return item.text.find("PhantomEngine.describe_type") !=
               std::string::npos;
      });
  ASSERT_NE(functionCompletion, moduleCompletions.items.end());
  EXPECT_EQ(functionCompletion->kind, "function");

  const std::string scriptingCode = "PhantomEngine.Scripting.";
  PhScriptCompletionResult scriptingCompletions = session->complete(
      scriptingCode, static_cast<int64_t>(scriptingCode.size()));
  ASSERT_TRUE(scriptingCompletions.success) << scriptingCompletions.diagnostic;
  auto typeCompletion = std::find_if(
      scriptingCompletions.items.begin(), scriptingCompletions.items.end(),
      [](const PhScriptCompletion &item) {
        return item.text.starts_with("PhantomEngine.Scripting.PhPythonRunner");
      });
  ASSERT_NE(typeCompletion, scriptingCompletions.items.end());
  EXPECT_EQ(typeCompletion->kind, "type");

  PhScriptResult setup =
      session->submit("import PhantomEngine\nsession = "
                      "PhantomEngine.Scripting.PhPythonRunner()");
  ASSERT_TRUE(setup.success) << setup.diagnostic;

  const std::string instanceCode = "session.";
  PhScriptCompletionResult instanceCompletions = session->complete(
      instanceCode, static_cast<int64_t>(instanceCode.size()));
  ASSERT_TRUE(instanceCompletions.success) << instanceCompletions.diagnostic;
  EXPECT_TRUE(std::any_of(
      instanceCompletions.items.begin(), instanceCompletions.items.end(),
      [](const PhScriptCompletion &item) {
        return item.text.find("session.submit") != std::string::npos;
      }));
  auto instanceSubmitCompletion = std::find_if(
      instanceCompletions.items.begin(), instanceCompletions.items.end(),
      [](const PhScriptCompletion &item) {
        return item.text.find("session.submit") != std::string::npos;
      });
  ASSERT_NE(instanceSubmitCompletion, instanceCompletions.items.end());
  EXPECT_EQ(instanceSubmitCompletion->kind, "method");
  EXPECT_TRUE(std::any_of(
      instanceCompletions.items.begin(), instanceCompletions.items.end(),
      [](const PhScriptCompletion &item) {
        return item.text.find("session.language") != std::string::npos;
      }));
  auto languageCompletion = std::find_if(
      instanceCompletions.items.begin(), instanceCompletions.items.end(),
      [](const PhScriptCompletion &item) {
        return item.text.find("session.language") != std::string::npos;
      });
  ASSERT_NE(languageCompletion, instanceCompletions.items.end());
  EXPECT_EQ(languageCompletion->kind, "property");
  EXPECT_NE(languageCompletion->detail.find("language:"), std::string::npos);
  EXPECT_TRUE(std::any_of(
      instanceCompletions.items.begin(), instanceCompletions.items.end(),
      [](const PhScriptCompletion &item) {
        return item.text.find("session.is_instance_of") != std::string::npos;
      }));
  auto isInstanceOfCompletion = std::find_if(
      instanceCompletions.items.begin(), instanceCompletions.items.end(),
      [](const PhScriptCompletion &item) {
        return item.text.find("session.is_instance_of") != std::string::npos;
      });
  ASSERT_NE(isInstanceOfCompletion, instanceCompletions.items.end());
  EXPECT_EQ(isInstanceOfCompletion->kind, "method");
  EXPECT_NE(isInstanceOfCompletion->detail.find("is_instance_of("),
            std::string::npos);

  PhScriptResult localSymbol =
      session->submit("session_local_completion_value = 123");
  ASSERT_TRUE(localSymbol.success) << localSymbol.diagnostic;

  const std::string localCode = "session_local_completion_";
  PhScriptCompletionResult localCompletions =
      session->complete(localCode, static_cast<int64_t>(localCode.size()));
  ASSERT_TRUE(localCompletions.success) << localCompletions.diagnostic;
  EXPECT_TRUE(
      std::any_of(localCompletions.items.begin(), localCompletions.items.end(),
                  [](const PhScriptCompletion &item) {
                    return item.text.find("session_local_completion_value") !=
                           std::string::npos;
                  }));

  auto otherSession = std::make_shared<PhPythonRunner>();
  PhScriptCompletionResult isolatedCompletions =
      otherSession->complete(localCode, static_cast<int64_t>(localCode.size()));
  ASSERT_TRUE(isolatedCompletions.success) << isolatedCompletions.diagnostic;
  EXPECT_FALSE(std::any_of(
      isolatedCompletions.items.begin(), isolatedCompletions.items.end(),
      [](const PhScriptCompletion &item) {
        return item.text.find("session_local_completion_value") !=
               std::string::npos;
      }));
}

TEST_F(PhantomPythonTest, CompletionIsPythonAccessible) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

runner = PhantomEngine.Scripting.PhPythonRunner()
code = "PhantomEngine.Scripting.PhPythonRunner."
result = runner.complete(code, len(code))
assert result.success
texts = [item.text for item in result.items]
assert any("submit" in text for text in texts)
submit = next(item for item in result.items if "submit" in item.text)
assert "submit(" in submit.detail
assert "code" in submit.detail
assert result.items[0].replacement_start == 0
assert result.items[0].replacement_end == len(code)

module_code = "PhantomEngine."
module_result = runner.complete(module_code, len(module_code))
assert module_result.success
module_item = next(item for item in module_result.items if item.text == "PhantomEngine.Scripting")
assert module_item.kind == "module"
function_item = next(item for item in module_result.items if "PhantomEngine.describe_type" in item.text)
assert function_item.kind == "function"

scripting_code = "PhantomEngine.Scripting."
scripting_result = runner.complete(scripting_code, len(scripting_code))
assert scripting_result.success
type_item = next(item for item in scripting_result.items if item.text.startswith("PhantomEngine.Scripting.PhPythonRunner"))
assert type_item.kind == "type"

runner.submit("import PhantomEngine\nsession = PhantomEngine.Scripting.PhPythonRunner()")
instance_code = "session."
instance_result = runner.complete(instance_code, len(instance_code))
assert instance_result.success
language = next(item for item in instance_result.items if "session.language" in item.text)
assert language.kind == "property"
assert "language:" in language.detail
is_instance_of = next(item for item in instance_result.items if "session.is_instance_of" in item.text)
assert is_instance_of.kind == "method"
assert "is_instance_of(" in is_instance_of.detail
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, ScriptResourceIsPythonAccessible) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine
import os

assert PhantomEngine.Resource.PhScriptResource.infer_language_for_path("/tmp/example.py") == "python"
infer_method = PhantomEngine.describe_method("ScriptResource", "infer_language_for_path")
assert infer_method["static"] is True
assert infer_method["parameters"][0]["name"] == "path"

script = PhantomEngine.Resource.PhScriptResource()
assert script.language == ""
script.language = "python"
assert script.empty
script.text = "print('resource run')"
assert not script.empty
assert script.content_bytes == len(script.text)

run_result = script.run()
assert run_result.success, run_result.diagnostic
assert "resource run" in run_result.output

script.text = "PhantomEngine.has_type('ScriptResource')"
auto_import_result = script.run()
assert auto_import_result.success, auto_import_result.diagnostic
assert auto_import_result.value is True

context = PhantomEngine.Scripting.PhScriptContext()
context.set_value("value", 7)
assert context.size == 1
assert context.names() == ["value"]
script.text = "print(value + 5)"
context_result = script.run_with_context(context)
assert context_result.success, context_result.diagnostic
assert "12" in context_result.output
assert context.remove_value("value")
assert context.empty

script.text = "result = value + 8"
dict_context_result = script.run_with_context({"value": 9})
assert dict_context_result.success, dict_context_result.diagnostic
assert dict_context_result.value == 17, dict_context_result.value

script_path = f"/tmp/phantom-script-resource-{os.getpid()}.py"
with open(script_path, "w", encoding="utf-8") as script_file:
    script_file.write("result = 'loaded script resource'\n")
loaded_script = PhantomEngine.Resource.PhScriptResource()
try:
    assert loaded_script.load_source(script_path)
    assert loaded_script.language == "python"
    assert "loaded script resource" in loaded_script.text
    loaded_result = loaded_script.run()
    assert loaded_result.success, loaded_result.diagnostic
    assert loaded_result.value == "loaded script resource"
finally:
    os.remove(script_path)

completion_code = "script."
script.text = completion_code
completion = script.complete(len(completion_code))
assert completion.success, completion.diagnostic
run_item = next(item for item in completion.items if item.display == "run()")
assert run_item.kind == "method"
assert "run(" in run_item.detail
code_item = next(item for item in completion.items if item.display == "text")
assert code_item.kind == "property"
assert "text:" in code_item.detail

desc = PhantomEngine.describe_object(script)
properties = {item["name"] for item in desc["allProperties"]}
methods = {item["name"] for item in desc["allMethods"]}
assert "text" in properties
assert "language" in properties
assert "load_source" in methods
assert "run_with_context" in methods
assert "complete" in methods

def _phantom_cleanup(*names):
    for name in names:
        globals().pop(name, None)

_phantom_cleanup(
    "os", "infer_method", "script", "run_result", "context",
    "context_result", "script_path", "script_file", "loaded_script", "loaded_result",
    "auto_import_result", "completion_code", "completion", "run_item",
    "code_item", "desc", "properties", "methods", "_phantom_cleanup")
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic << "\n" << result.error;
}

TEST_F(PhantomPythonTest, TextResourceIsPythonAccessible) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine
import os

text = PhantomEngine.Resource.PhTextResource()
assert text.empty
assert text.line_count == 0
text.text = "hello\npython"
assert not text.empty
assert text.content_bytes == len(text.text)
assert text.line_count == 2
assert text.is_instance_of("TextResource")

text_path = f"/tmp/phantom-text-resource-{os.getpid()}.txt"
with open(text_path, "w", encoding="utf-8") as text_file:
    text_file.write("loaded\ntext\nresource")
loaded_text = PhantomEngine.Resource.PhTextResource()
try:
    assert loaded_text.load_source(text_path)
    assert loaded_text.text == "loaded\ntext\nresource"
    assert loaded_text.line_count == 3
finally:
    os.remove(text_path)

desc = PhantomEngine.describe_object(text)
properties = {item["name"] for item in desc["allProperties"]}
methods = {item["name"] for item in desc["allMethods"]}
assert "text" in properties
assert "line_count" in properties
assert "source_path" in properties
assert "load_source" in methods
assert "save_source" in methods

asset_server = PhantomEngine.PhEngine().get_subsystem("AssetServer")
assert "TextResource" in asset_server.available_asset_types()

resource_server = PhantomEngine.PhEngine().get_subsystem("ResourceServer")
resource_server.destroy("python-reflected-text-resource")
created = resource_server.create("TextResource", "python-reflected-text-resource")
assert created is not None
assert created.type_name == "TextResource"
created.text = "from resource server"
assert created.line_count == 1
assert resource_server.find_by_id("python-reflected-text-resource").text == "from resource server"
assert resource_server.create("__MissingResourceType", "missing") is None
resource_server.destroy("python-reflected-text-resource")

def _phantom_cleanup(*names):
    for name in names:
        globals().pop(name, None)

_phantom_cleanup(
    "os", "text", "text_path", "text_file", "loaded_text", "desc",
    "properties", "methods", "asset_server", "resource_server",
    "created", "_phantom_cleanup")
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic << "\n" << result.error;
}

TEST_F(PhantomPythonTest, ReflectedMethodFailureRaisesDiagnostic) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

runner = PhantomEngine.Scripting.PhPythonRunner()
runner.language = "python"
assert runner.language == "python"

entry = runner.submit("print('bound method ok')")
assert entry.success
assert "bound method ok" in entry.output
value_entry = runner.submit("result = {'x': 5, 'label': 'ok'}")
assert value_entry.success
assert value_entry.value["x"] == 5, value_entry.value
assert value_entry.value["label"] == "ok", value_entry.value
context_entry = runner.submit_with_context("result = value * 2", {"value": 4})
assert context_entry.success, context_entry.diagnostic
assert context_entry.value == 8, context_entry.value

try:
    runner.submit()
    raise AssertionError("expected argument count failure")
except RuntimeError as e:
    msg = str(e)
    assert "submit" in msg
    assert "expects" in msg

try:
    runner.submit(123)
    raise AssertionError("expected type mismatch failure")
except RuntimeError as e:
    msg = str(e)
    assert "submit" in msg
    assert "type mismatch" in msg

try:
    runner.language = 123
    raise AssertionError("expected property type mismatch")
except RuntimeError as e:
    msg = str(e)
    assert "language" in msg
    assert "type mismatch" in msg

try:
    PhantomEngine.Scripting.PhPythonRunner(123)
    raise AssertionError("expected constructor failure")
except RuntimeError as e:
    msg = str(e)
    assert "PythonRunner" in msg
    assert "constructor" in msg
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
  EXPECT_TRUE(result.error.empty());
}

TEST_F(PhantomPythonTest, GraphSceneCreatesAndConnectsNodesFromPython) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

scene = PhantomEngine.SceneGraph.PhGraphScene()
tick = scene.graph.create_node("TickNode")
script = scene.graph.create_node("OnceNode")
assert tick is not None
assert script is not None
assert tick.type_name == "TickNode", tick.type_name
assert script.type_name == "OnceNode", script.type_name
assert scene.graph.node_count == 2
assert len(scene.graph.nodes) == 2
assert len(scene.graph.all_nodes) == 2
assert scene.graph.find_node(tick.id).id == tick.id
assert scene.graph.find_node_recursive(script.id).id == script.id
assert scene.graph.create_node("__missing_node_type__") is None

connection = scene.graph.connect_by_port_names(tick, "tick", script, "in")
assert connection is not None
assert connection.valid
assert scene.graph.connection_count == 1
assert len(scene.graph.connections) == 1
assert len(scene.graph.all_connections) == 1
assert scene.graph.find_connection(connection.id).id == connection.id
assert connection.from_port.name == "tick"
assert connection.to_port.name == "in"
assert connection.from_port.node.id == tick.id
assert connection.to_port.node.id == script.id
assert scene.graph.find_port(connection.from_port_id).id == connection.from_port.id
assert len(scene.graph.connections_for_node(script)) == 1
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, SceneLifecycleIsScriptableFromPython) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

assert PhantomEngine.has_enum("SceneState")
assert PhantomEngine.Scene.PhSceneState.to_string(PhantomEngine.Scene.PhSceneState.Running) == "Running"
assert PhantomEngine.Scene.PhSceneState.from_string("Paused") == PhantomEngine.Scene.PhSceneState.Paused
state_enum = PhantomEngine.describe_enum("SceneState")
assert state_enum["values"]["Running"] == PhantomEngine.Scene.PhSceneState.Running
assert any(item["name"] == "Paused" for item in state_enum["valueList"])
state_type = PhantomEngine.describe_type("SceneState")
assert state_type["enum"] is True
assert state_type["enumValues"]["Stopped"] == PhantomEngine.Scene.PhSceneState.Stopped

scene = PhantomEngine.SceneGraph.PhGraphScene()
script = scene.graph.create_node("OnceNode")
assert script is not None
assert scene.scene_type == PhantomEngine.Scene.PhSceneType.SceneGraph
assert scene.scene_state == PhantomEngine.Scene.PhSceneState.Stopped
scene_state_property = PhantomEngine.describe_property(scene, "scene_state")
assert scene_state_property["enumName"] == "SceneState"
assert scene_state_property["enumValues"]["Running"] == PhantomEngine.Scene.PhSceneState.Running
scene_type_property = PhantomEngine.describe_property(scene, "scene_type")
assert scene_type_property["enumName"] == "SceneType"
assert scene_type_property["enumValues"]["SceneGraph"] == PhantomEngine.Scene.PhSceneType.SceneGraph
math = scene.graph.create_node("MathNode")
assert math is not None
operation_property = PhantomEngine.describe_property(math, "operation")
assert operation_property["enumName"] == "MathOperation"
assert operation_property["enumValues"]["Multiply"] == PhantomEngine.Graph.PhMathOperation.Multiply
math.operation = "Multiply"
assert math.operation == PhantomEngine.Graph.PhMathOperation.Multiply
math.set_property("operation", "Divide")
assert math.operation == PhantomEngine.Graph.PhMathOperation.Divide
assert scene.loaded is False
assert not scene.is_running()
assert scene.find_object_by_id(script.id).id == script.id
assert any(obj.id == script.id for obj in scene.collect_objects())

scene.set_render_target_size(640, 480)
assert scene.render_target_width == 640
assert scene.render_target_height == 480
assert scene.render_target_width == 640
assert scene.render_target_height == 480
assert scene.resolved_fps > 0

scene.load()
assert scene.loaded is True
assert scene.is_loaded()
scene.start()
assert scene.is_running()
assert scene.scene_state == PhantomEngine.Scene.PhSceneState.Running
scene.pause()
assert not scene.is_running()
assert scene.scene_state == PhantomEngine.Scene.PhSceneState.Paused
scene.step()
scene.resume()
assert scene.scene_state == PhantomEngine.Scene.PhSceneState.Running
scene.update(0.016)
scene.stop()
assert scene.scene_state == PhantomEngine.Scene.PhSceneState.Stopped
scene.unload()
assert scene.loaded is False

assert "start" in PhantomEngine.method_names(scene)
assert "running" not in PhantomEngine.property_names(scene)
assert "process_node" in PhantomEngine.method_names(scene.graph)
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, SceneNodeFactoriesAreScriptableFromPython) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

sceneComposite = PhantomEngine.SceneComposite.PhSceneComposite()
node2d = sceneComposite.create_layer("Python 2D")
assert node2d.type_name == "Layer", node2d.type_name
assert node2d.parent.id == sceneComposite.root_layer.id
child2d = node2d.create_child("Child 2D")
assert child2d.parent.id == node2d.id
component2d = node2d.create_component("SpriteLayerComponent")
assert component2d is not None
assert component2d.type_name == "SpriteLayerComponent", component2d.type_name
component2d.flip_horizontal = True
assert component2d.flip_horizontal is True
assert node2d.find_component("SpriteLayerComponent").id == component2d.id
assert sceneComposite.find_object_by_id(node2d.id).id == node2d.id
assert sceneComposite.find_object_by_id(component2d.id).id == component2d.id
preset2d = sceneComposite.create_layer_with_component("SpriteLayerComponent")
assert preset2d.name == "Sprite", preset2d.name
assert preset2d.find_component("SpriteLayerComponent") is not None
configured2d = sceneComposite.create_layer_with_component_properties(
    "SpriteLayerComponent",
    {"flipHorizontal": True},
    "Configured 2D",
)
assert configured2d is not None
configured_component2d = configured2d.find_component("SpriteLayerComponent")
assert configured_component2d.flip_horizontal is True

scene3d = PhantomEngine.Scene3d.PhScene3d()
node3d = scene3d.create_node("Python 3D")
assert node3d.type_name == "Node3d", node3d.type_name
assert node3d.parent.id == scene3d.root_node.id
child3d = node3d.create_child("Child 3D")
assert child3d.parent.id == node3d.id
component3d = node3d.create_component("Component3d")
assert component3d is not None
assert component3d.type_name == "Component3d", component3d.type_name
component3d.script_language = "python"
assert component3d.script_language == "python"
assert node3d.find_component("Component3d").id == component3d.id
assert scene3d.find_object_by_id(node3d.id).id == node3d.id
assert scene3d.find_object_by_id(component3d.id).id == component3d.id
preset3d = scene3d.create_node_with_component("Component3d", "Runner")
assert preset3d.name == "Runner", preset3d.name
assert preset3d.find_component("Component3d") is not None
configured3d = scene3d.create_node_with_component_properties(
    "Component3d",
    {"name": "Configured Script"},
    "Configured 3D",
)
assert configured3d is not None
configured_component3d = configured3d.find_component("Component3d")
assert configured_component3d.name == "Configured Script"

assert node2d.create_component("__missing_component__") is None
assert node3d.create_component("__missing_component__") is None
assert sceneComposite.create_layer_with_component("__missing_component__") is None
assert scene3d.create_node_with_component("__missing_component__") is None
assert sceneComposite.create_layer_with_component_properties(
    "SpriteLayerComponent", {"__missing_property__": True}, "Bad 2D"
) is None
assert scene3d.create_node_with_component_properties(
    "Component3d", {"__missing_property__": True}, "Bad 3D"
) is None
assert "create_layer" in PhantomEngine.method_names(sceneComposite)
assert "create_node" in PhantomEngine.method_names(scene3d)
assert "create_layer_with_component" in PhantomEngine.method_names(sceneComposite)
assert "create_node_with_component" in PhantomEngine.method_names(scene3d)
assert "create_layer_with_component_properties" in PhantomEngine.method_names(sceneComposite)
assert "create_node_with_component_properties" in PhantomEngine.method_names(scene3d)
assert "create_component" in PhantomEngine.method_names(node2d)
assert "create_component" in PhantomEngine.method_names(node3d)
assert "create_component_with_properties" in PhantomEngine.method_names(node2d)
assert "create_component_with_properties" in PhantomEngine.method_names(node3d)
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, SceneComponentCatalogsAreScriptableFromPython) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

sceneComposite = PhantomEngine.SceneComposite.PhSceneComposite()
names2d = sceneComposite.component_type_names
assert "SpriteLayerComponent" in names2d, names2d
assert names2d == sorted(names2d), names2d
script2d = sceneComposite.describe_component_type("SpriteLayerComponent")
assert script2d["typeName"] == "SpriteLayerComponent", script2d
assert script2d["displayName"] == "Sprite", script2d
assert script2d["category"] == "Composite", script2d
assert script2d["constructible"] is True, script2d
assert any(prop["name"] == "flipHorizontal" for prop in script2d["properties"]), script2d
catalog2d = sceneComposite.component_type_catalog
assert any(item["typeName"] == "SpriteLayerComponent" for item in catalog2d), catalog2d
assert sceneComposite.describe_component_type("__missing_component__") == {}

scene3d = PhantomEngine.Scene3d.PhScene3d()
names3d = scene3d.component_type_names
assert "Component3d" in names3d, names3d
assert names3d == sorted(names3d), names3d
script3d = scene3d.describe_component_type("Component3d")
assert script3d["typeName"] == "Component3d", script3d
assert script3d["displayName"] == "Script", script3d
assert script3d["category"] == "3D", script3d
assert script3d["constructible"] is True, script3d
# Where the script comes from is on PhObject now, not on the component: one
# value that every object has rather than five fields on a class made to hold
# them. What is left here is the component\'s own.
assert any(prop["name"] == "node" for prop in script3d["properties"]), script3d
catalog3d = scene3d.component_type_catalog
assert any(item["typeName"] == "Component3d" for item in catalog3d), catalog3d
assert scene3d.describe_component_type("__missing_component__") == {}
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, GraphSceneListsNodeTypesFromPython) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

scene = PhantomEngine.SceneGraph.PhGraphScene()
names = scene.graph.node_type_names
assert "GraphNode" in names
assert "MathNode" in names
assert "TickNode" in names
assert names == sorted(names), names

math = scene.graph.describe_node_type("MathNode")
assert math["typeName"] == "MathNode"
assert math["category"] == "Math"
assert math["inputCount"] >= 2
assert math["outputCount"] >= 1
assert any(
    port["name"] == "out" and port["dataType"] == "channels"
    for port in math["outputs"]
), math["outputs"]
assert scene.graph.describe_node_type("__missing_node_type__") == {}

catalog = scene.graph.node_type_catalog
assert len(catalog) >= len(names)
by_name = {item["typeName"]: item for item in catalog}
assert by_name["MathNode"]["category"] == "Math"
assert any(port["kind"] == "exec" for port in by_name["TickNode"]["outputs"])
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, GraphNodePortsAreEditableFromPython) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

scene = PhantomEngine.SceneGraph.PhGraphScene()
source = scene.graph.create_node("GraphNode")
target = scene.graph.create_node("GraphNode")
source.name = "Source"
target.name = "Target"

out_port = source.add_data_output("payload", "string")
default_in = target.add_data_input("payload")
exec_in = target.add_exec_input("trigger")
exec_out = source.add_exec_output("done")

assert out_port.name == "payload"
assert out_port.data_type == "string"
assert out_port.is_output()
assert out_port.is_data()
assert default_in.data_type == "any"
assert exec_in.is_exec()
assert exec_out.is_exec()
assert source.output_count == 2
assert target.input_count == 2
assert source.port_count == 2
assert target.port_count == 2
assert source.find_output("payload").id == out_port.id
assert target.find_input("payload").id == default_in.id

connection = scene.graph.connect_by_port_names(source, "payload", target, "payload")
assert connection is not None
assert connection.valid
assert scene.graph.connection_count == 1

assert target.remove_port_by_name("trigger")
assert not target.remove_port_by_name("trigger")
assert target.input_count == 1
source.remove_port(exec_out)
assert source.output_count == 1
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, GraphScenePortValuesAreScriptableFromPython) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

scene = PhantomEngine.SceneGraph.PhGraphScene()
source = scene.graph.create_node("GraphNode")
target = scene.graph.create_node("GraphNode")
source.add_data_output("payload", "string")
target.add_data_input("payload", "string")
assert scene.graph.connect_by_port_names(source, "payload", target, "payload") is not None

assert scene.graph.set_output_value(source, "payload", "hello graph")
assert scene.graph.get_output_value(source, "payload") == "hello graph"
assert scene.graph.set_output_value_by_node_id(source.id, "payload", "hello by id")
assert scene.graph.get_output_value_by_node_id(source.id, "payload") == "hello by id"

output_port = source.find_output("payload")
assert scene.graph.set_port_value_by_id(output_port.id, "hello by port")
assert scene.graph.get_port_value_by_id(output_port.id) == "hello by port"

scene.graph.process()
assert scene.graph.get_input_value(target, "payload") == "hello by port"
assert scene.graph.get_input_value_by_node_id(target.id, "payload") == "hello by port"

assert not scene.graph.set_output_value(source, "missing", "value")
assert not scene.graph.set_input_value_by_node_id("__missing_node__", "payload", "value")
assert scene.graph.get_output_value(source, "missing") is None
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

// A class in a script file is a node kind: the graph creates it by name, ticks
// it with everything else, and the values move through the pins it declared.
// This is what replaced the node that ran a string of code -- one execution
// model instead of two.
// Slow work from a script, off the graph thread. This is what the node that ran
// a string of code could do and the class-based one could not: a script that
// takes a moment has to keep the graph ticking while it does.
TEST_F(PhantomPythonTest, AScriptCanDoItsWorkOffTheGraphThread) {
  auto *assetServer = PhEngine::instance().findSubsystem<PhAssetServer>();
  ASSERT_NE(assetServer, nullptr);

  const auto oldAssetsRoot = PhFilePath::assetsRoot();
  const auto root =
      std::filesystem::temp_directory_path() / "PhantomPythonAsyncNodeTest";
  const auto assets = root / "assets";
  const auto assetPath = assets / "Slow.py.asset";

  std::filesystem::remove_all(root);
  std::filesystem::create_directories(assets);
  PhFilePath::setAssetsRoot(assets);

  ASSERT_TRUE(assetServer->createAsset("ScriptResource",
                                       PhFilePath::toUtf8(assetPath)));
  auto script = std::dynamic_pointer_cast<PhScriptResource>(
      assetServer->openAsset(PhFilePath::toUtf8(assetPath)));
  ASSERT_TRUE(script);
  script->setLanguage("python");
  script->setSourcePath(PhFilePath::toUtf8(assets / "Slow.py"));
  script->setText(R"PY(
import threading
import time

from PhantomEngine import input_port, output_port
from PhantomEngine.Graph import PhAsyncGraphNode

class Slow(PhAsyncGraphNode):
    text: str = input_port("")
    out: str = output_port("")
    thread_name: str = output_port("")

    def prepare_job(self):
        # Graph thread: decide, and read what was snapshotted onto the members.
        return self.text != ""

    def run_job(self):
        # Worker thread. Its own members and nothing else.
        time.sleep(0.05)
        self.out = self.text + "-slow"
        self.thread_name = threading.current_thread().name
)PY");

  PhScriptModuleSource source;
  source.id = "asset:" + script->id();
  source.code = script->text();
  const PhScriptModuleResult loaded =
      scriptingServer->loadModule("python", source);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;
  ASSERT_EQ(loaded.classes.size(), 1u);
  EXPECT_EQ(loaded.classes.front().baseTypeName, "AsyncGraphNode");

  PhScriptResult result = scriptingServer->runString(R"PY(
import threading
import PhantomEngine

scene = PhantomEngine.SceneGraph.PhGraphScene()
node = scene.graph.create_node("Slow")
assert node is not None, "an async class is not a node kind"

scene.load()
scene.start()
assert scene.graph.set_input_value(node, "text", "go")

# The graph keeps ticking while the job runs -- process_until_idle is what
# waits for it, rather than the node blocking the frame it started on.
ticks = scene.graph.process_until_idle(600, 5)
assert ticks >= 1, ticks
assert scene.graph.get_output_value(node, "out") == "go-slow", \
    scene.graph.get_output_value(node, "out")

# And the work really happened somewhere else.
ran_on = scene.graph.get_output_value(node, "thread_name")
assert ran_on != threading.current_thread().name, ran_on
scene.stop()
scene.unload()
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;

  scriptingServer->unloadModule("python", source.id);
  PhFilePath::setAssetsRoot(oldAssetsRoot);
  std::filesystem::remove_all(root);
}

// Exec pins, end to end: a script waits to be pulsed, and pulses something
// else when it is done. Without trigger() the outgoing pin was decoration --
// declared, drawn, and impossible to fire from the language that declared it.
TEST_F(PhantomPythonTest, AScriptNodeWaitsForAPulseAndSendsOneOn) {
  auto *assetServer = PhEngine::instance().findSubsystem<PhAssetServer>();
  ASSERT_NE(assetServer, nullptr);

  const auto oldAssetsRoot = PhFilePath::assetsRoot();
  const auto root =
      std::filesystem::temp_directory_path() / "PhantomPythonExecPinTest";
  const auto assets = root / "assets";
  const auto assetPath = assets / "Relay.py.asset";

  std::filesystem::remove_all(root);
  std::filesystem::create_directories(assets);
  PhFilePath::setAssetsRoot(assets);

  ASSERT_TRUE(assetServer->createAsset("ScriptResource",
                                       PhFilePath::toUtf8(assetPath)));
  auto script = std::dynamic_pointer_cast<PhScriptResource>(
      assetServer->openAsset(PhFilePath::toUtf8(assetPath)));
  ASSERT_TRUE(script);
  script->setLanguage("python");
  script->setSourcePath(PhFilePath::toUtf8(assets / "Relay.py"));
  script->setText(R"PY(
from PhantomEngine import input_port, output_port
from PhantomEngine.Graph import PhGraphNode, PhExec

class Relay(PhGraphNode):
    go: PhExec = input_port()
    text: str = input_port("")
    out: str = output_port("")
    done: PhExec = output_port()

    def process(self):
        self.out = self.text + "-relayed"
        self.trigger("done")
)PY");

  PhScriptModuleSource source;
  source.id = "asset:" + script->id();
  source.code = script->text();
  const PhScriptModuleResult loaded =
      scriptingServer->loadModule("python", source);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;
  ASSERT_EQ(loaded.classes.size(), 1u);
  ASSERT_EQ(loaded.classes.front().ports.size(), 4u);

  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

scene = PhantomEngine.SceneGraph.PhGraphScene()
tick = scene.graph.create_node("TickNode")
relay = scene.graph.create_node("Relay")
sink = scene.graph.create_node("Relay")
assert relay is not None and sink is not None

# An exec input means "run when pulsed", which the node worked out for itself.
assert str(relay.execution_policy) != "0", relay.execution_policy

assert scene.graph.connect_by_port_names(tick, "tick", relay, "go") is not None
assert scene.graph.connect_by_port_names(relay, "done", sink, "go") is not None
assert scene.graph.connect_by_port_names(relay, "out", sink, "text") is not None

scene.load()
scene.start()
assert scene.graph.set_input_value(relay, "text", "go")
scene.graph.process_until_idle(64, 1)

# The first ran because the tick pulsed it; the second because the first did.
assert scene.graph.get_output_value(relay, "out") == "go-relayed", \
    scene.graph.get_output_value(relay, "out")
assert scene.graph.get_output_value(sink, "out") == "go-relayed-relayed", \
    scene.graph.get_output_value(sink, "out")
scene.stop()
scene.unload()
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;

  scriptingServer->unloadModule("python", source.id);
  PhFilePath::setAssetsRoot(oldAssetsRoot);
  std::filesystem::remove_all(root);
}

TEST_F(PhantomPythonTest, AScriptClassIsANodeKindTheGraphRuns) {
  auto *assetServer = PhEngine::instance().findSubsystem<PhAssetServer>();
  ASSERT_NE(assetServer, nullptr);

  const auto oldAssetsRoot = PhFilePath::assetsRoot();
  const auto root =
      std::filesystem::temp_directory_path() / "PhantomPythonGraphNodeTest";
  const auto assets = root / "assets";
  const auto assetPath = assets / "Suffix.py.asset";

  std::filesystem::remove_all(root);
  std::filesystem::create_directories(assets);
  PhFilePath::setAssetsRoot(assets);

  ASSERT_TRUE(assetServer->createAsset("ScriptResource",
                                       PhFilePath::toUtf8(assetPath)));
  auto script = std::dynamic_pointer_cast<PhScriptResource>(
      assetServer->openAsset(PhFilePath::toUtf8(assetPath)));
  ASSERT_TRUE(script);
  script->setLanguage("python");
  script->setSourcePath(PhFilePath::toUtf8(assets / "Suffix.py"));
  script->setText(R"PY(
from PhantomEngine import input_port, output_port
from PhantomEngine.Graph import PhGraphNode

class Suffix(PhGraphNode):
    text: str = input_port("")
    out: str = output_port("")

    def process(self):
        self.out = self.text + "-done"
)PY");

  PhScriptModuleSource source;
  // The asset is the module, which is what lets a node built from nothing but
  // the type name find the code again.
  source.id = "asset:" + script->id();
  source.code = script->text();
  // Through the server, not the domain: this is where a described class becomes
  // a type in the registry, and so a kind the graph can build by name.
  const PhScriptModuleResult loaded =
      scriptingServer->loadModule("python", source);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;
  ASSERT_EQ(loaded.classes.size(), 1u) << loaded.diagnostic;
  EXPECT_EQ(loaded.classes.front().baseTypeName, "GraphNode");
  ASSERT_EQ(loaded.classes.front().ports.size(), 2u);
  ASSERT_NE(PhTypeRegistry::findType("Suffix"), nullptr);

  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

scene = PhantomEngine.SceneGraph.PhGraphScene()
node = scene.graph.create_node("Suffix")
assert node is not None, "the class is not a node kind"
assert node.type_name == "Suffix", node.type_name

# The pins it declared, said in the graph's own vocabulary.
assert node.find_input("text") is not None, [p.name for p in node.ports]
assert node.find_input("text").data_type == "string"
assert node.find_output("out").data_type == "string"

scene.load()
scene.start()
assert scene.graph.set_input_value(node, "text", "go")
scene.graph.process_until_idle(64, 1)
assert scene.graph.get_output_value(node, "out") == "go-done", \
    scene.graph.get_output_value(node, "out")
scene.stop()
scene.unload()
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;

  scriptingServer->unloadModule("python", source.id);
  PhFilePath::setAssetsRoot(oldAssetsRoot);
  std::filesystem::remove_all(root);
}

TEST_F(PhantomPythonTest, GraphSceneArchiveRoundTripsFromPython) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import os
import PhantomEngine

scene = PhantomEngine.SceneGraph.PhGraphScene()
source = scene.graph.create_node("GraphNode")
target = scene.graph.create_node("GraphNode")
source.name = "Source"
target.name = "Target"
source.add_data_output("payload", "string")
target.add_data_input("payload", "string")
connection = scene.graph.connect_by_port_names(source, "payload", target, "payload")
assert connection is not None

text = scene.graph.dump_archive("json")
assert "GraphNode" in text
assert "payload" in text

loaded = PhantomEngine.SceneGraph.PhGraphScene()
assert loaded.graph.load_archive_text(text, "json")
assert loaded.graph.node_count == 2
assert loaded.graph.connection_count == 1
loaded_source = loaded.graph.find_node(source.id)
assert loaded_source is not None
assert loaded_source.find_output("payload").data_type == "string"

path = "/tmp/phantom_python_graph.graph"
try:
    assert scene.save_to_file(path)
    file_loaded = PhantomEngine.SceneGraph.PhGraphScene()
    assert file_loaded.load_from_file(path)
    assert file_loaded.graph.node_count == 2
    assert file_loaded.graph.connection_count == 1
finally:
    try:
        os.remove(path)
    except FileNotFoundError:
        pass
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, RunStringWithContextExposesPythonGlobals) {
  PhScriptContext context;
  context.setValue("answer", int64_t(42));
  context.setValue("label", "ctx");
  context.setValue("context", "reserved-context");
  context.setValue("result", "reserved-result");

  PhScriptResult result = scriptingServer->runStringWithContext(
      R"PY(
assert context["answer"] == 42
assert context["context"] == "reserved-context"
assert context["result"] == "reserved-result"
assert result != "reserved-result"
assert answer == 42
result = answer + 1
print(label)
)PY",
      "python", context);

  ASSERT_TRUE(result.success) << result.diagnostic;
  EXPECT_EQ(result.value.toInteger(), 43);
  EXPECT_NE(result.output.find("ctx"), std::string::npos);
  EXPECT_TRUE(result.error.empty());

  PhScriptResult cleanup =
      scriptingServer->runString("assert 'answer' not in globals()\n"
                                 "assert 'context' not in globals()\n",
                                 "python");
  ASSERT_TRUE(cleanup.success) << cleanup.diagnostic;
}

TEST_F(PhantomPythonTest, RunStringReturnsPythonCollectionResult) {
  PhScriptResult typed =
      scriptingServer->runString("result = [1, 2, 3]\n", "python");
  ASSERT_TRUE(typed.success) << typed.diagnostic;
  auto typedValues = typed.value.getAs<std::vector<int>>();
  ASSERT_TRUE(typedValues);
  ASSERT_EQ(typedValues->size(), 3u);
  EXPECT_EQ((*typedValues)[0], 1);
  EXPECT_EQ((*typedValues)[2], 3);

  PhScriptResult mixed = scriptingServer->runString(
      R"PY(
result = [1, "two", 3.5, None, {"nested": ("x", 2)}]
)PY",
      "python");
  ASSERT_TRUE(mixed.success) << mixed.diagnostic;

  auto values = mixed.value.getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(values);
  ASSERT_EQ(values->size(), 5u);
  EXPECT_EQ((*values)[0].toInteger(), 1);
  EXPECT_EQ((*values)[1].toString(), "two");
  EXPECT_DOUBLE_EQ((*values)[2].toReal(), 3.5);
  EXPECT_TRUE((*values)[3].isNull());

  auto nested = (*values)[4].getAs<std::map<std::string, PhVariant>>();
  ASSERT_TRUE(nested);
  auto nestedTuple = nested->at("nested").getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(nestedTuple);
  ASSERT_EQ(nestedTuple->size(), 2u);
  EXPECT_EQ((*nestedTuple)[0].toString(), "x");
  EXPECT_EQ((*nestedTuple)[1].toInteger(), 2);
}

TEST_F(PhantomPythonTest, ScriptClassBecomesTheComponentType) {
  PhLayerComponent component;
  component.setName("Before Python");
  PhScriptHost::ensure(component).setScriptAsset(phTestScriptRef(R"PY(
from PhantomEngine.SceneComposite import PhLayerComponent

class Probe(PhLayerComponent):
    speed = 2.5
    label = "idle"

    def rename(self):
        assert self.name == "Before Python", self.name
        self.name = "Updated By Python"
        return self.name
)PY",
                                                                 "python"));

  ASSERT_TRUE(component.reloadScript())
      << PhScriptHost::ensure(component).scriptDiagnostic();
  // Calling into a script means the script has to be running, which is what
  // starting the object does; loading one no longer executes anything.
  ASSERT_TRUE(PhScriptHost::ensure(component).attachScript())
      << PhScriptHost::ensure(component).scriptDiagnostic();

  // The user's class *is* the component type, all the way through the generic
  // object API.
  EXPECT_EQ(component.typeName(), "Probe");
  EXPECT_TRUE(component.isInstanceOf("Probe"));
  EXPECT_TRUE(component.isInstanceOf("LayerComponent"));

  // Exported members are reflected properties, per instance.
  EXPECT_DOUBLE_EQ(component.getProperty("speed").toDouble(), 2.5);
  EXPECT_EQ(component.getProperty("label").toString(), "idle");
  EXPECT_TRUE(component.setProperty("speed", 9.0));
  EXPECT_DOUBLE_EQ(component.getProperty("speed").toDouble(), 9.0);

  // ...and its methods are reflected methods, with `self` bound to this very
  // component rather than a copy of it.
  const PhVariant renamed = component.invoke("rename");
  EXPECT_EQ(renamed.toString(), "Updated By Python");
  EXPECT_EQ(component.name(), "Updated By Python");
}

// An enum the script declares becomes a reflected one, so the member gets a
// dropdown instead of a number to guess at -- and the script keeps seeing its
// own member, not the integer the engine stores.
TEST_F(PhantomPythonTest, ScriptEnumsBecomeChoices) {
  PhLayerComponent component;
  PhScriptHost::ensure(component).setScriptAsset(phTestScriptRef(R"PY(
from enum import Enum
from PhantomEngine.SceneComposite import PhLayerComponent

class Season(Enum):
    SPRING = 1
    SUMMER = 2
    AUTUMN = 3
    WINTER = 4

class Calendar(PhLayerComponent):
    season: Season = Season.AUTUMN

    def named(self):
        return self.season.name
)PY",
                                                                 "python"));

  ASSERT_TRUE(component.reloadScript())
      << PhScriptHost::ensure(component).scriptDiagnostic();

  PhEnumInfo *declared = PhTypeRegistry::findEnumInfo("Season");
  ASSERT_NE(declared, nullptr)
      << "the script's enum did not reach the registry";
  EXPECT_EQ(declared->values().size(), 4u);
  EXPECT_EQ(declared->toString(3), "AUTUMN");
  EXPECT_EQ(declared->fromString("WINTER"), 4);

  // Which enum the member holds, said the way a native property says it. This
  // is the whole point: it is what the panel reads to build the dropdown.
  const PhPropertyInfo *property = component.typeInfo()->findProperty("season");
  ASSERT_NE(property, nullptr);
  ASSERT_NE(property->enumInfo(), nullptr);
  EXPECT_EQ(property->enumInfo()->name(), "Season");
  EXPECT_EQ(component.getProperty("season").toInt64(), 3);

  ASSERT_TRUE(PhScriptHost::ensure(component).attachScript())
      << PhScriptHost::ensure(component).scriptDiagnostic();
  // The engine stores a number; the script is handed its own member back.
  EXPECT_EQ(component.invoke("named").toString(), "AUTUMN");
  EXPECT_TRUE(component.setProperty("season", int64_t(1)));
  EXPECT_EQ(component.getProperty("season").toInt64(), 1);
  EXPECT_EQ(component.invoke("named").toString(), "SPRING");
}

TEST_F(PhantomPythonTest, ScriptClassCanReachItsOwningNode) {
  PhLayer node;
  node.setName("Node Before Python");

  auto component = std::make_shared<PhLayerComponent>();
  PhScriptHost::ensure(*component)
      .setScriptAsset(phTestScriptRef(R"PY(
from PhantomEngine.SceneComposite import PhLayerComponent

class NodeToucher(PhLayerComponent):
    def touch(self):
        node = self.layer
        assert node is not None
        assert node.name == "Node Before Python", node.name
        node.name = "Node Updated By Python"
        return node.name
)PY",
                                      "python"));

  node.addComponent(component);
  ASSERT_EQ(component->layer(), &node);
  ASSERT_TRUE(component->reloadScript())
      << PhScriptHost::ensure(*component).scriptDiagnostic();
  // Calling into a script means the script has to be running, which is what
  // starting the object does; loading one no longer executes anything.
  ASSERT_TRUE(PhScriptHost::ensure(*component).attachScript())
      << PhScriptHost::ensure(*component).scriptDiagnostic();

  EXPECT_EQ(component->invoke("touch").toString(), "Node Updated By Python");
  EXPECT_EQ(node.name(), "Node Updated By Python");
}

TEST_F(PhantomPythonTest, ScriptClassLifecycleHooksRun) {
  PhLayerComponent component;
  PhScriptHost::ensure(component).setScriptAsset(phTestScriptRef(R"PY(
from PhantomEngine.SceneComposite import PhLayerComponent

class Ticker(PhLayerComponent):
    started = 0
    elapsed = 0.0

    def on_start(self):
        self.started = self.started + 1

    def on_update(self, delta):
        self.elapsed = self.elapsed + delta
)PY",
                                                                 "python"));

  ASSERT_TRUE(component.reloadScript())
      << PhScriptHost::ensure(component).scriptDiagnostic();

  component.startNode();
  component.updateNode(0.25);
  component.updateNode(0.25);

  EXPECT_EQ(component.getProperty("started").toInteger(), 1);
  EXPECT_DOUBLE_EQ(component.getProperty("elapsed").toDouble(), 0.5);

  component.stopNode();
}

TEST_F(PhantomPythonTest, ScriptClassSurvivesAReloadWithItsState) {
  PhLayerComponent component;
  PhScriptHost::ensure(component).setScriptAsset(phTestScriptRef(R"PY(
from PhantomEngine.SceneComposite import PhLayerComponent

class Keeper(PhLayerComponent):
    value = 1.0
)PY",
                                                                 "python"));

  ASSERT_TRUE(component.reloadScript())
      << PhScriptHost::ensure(component).scriptDiagnostic();
  ASSERT_TRUE(component.setProperty("value", 42.0));

  ASSERT_TRUE(PhScriptHost::ensure(component).reattachScript())
      << PhScriptHost::ensure(component).scriptDiagnostic();
  EXPECT_DOUBLE_EQ(component.getProperty("value").toDouble(), 42.0);
}

TEST_F(PhantomPythonTest, ABrokenScriptLeavesTheComponentUsable) {
  PhLayerComponent component;
  PhScriptHost::ensure(component).setScriptAsset(
      phTestScriptRef("this is not python\n", "python"));

  EXPECT_FALSE(component.reloadScript());
  EXPECT_FALSE(PhScriptHost::ensure(component).scriptDiagnostic().empty());
  // Still a component, still in the scene, just unscripted.
  EXPECT_EQ(component.typeName(), "LayerComponent");
  component.startNode();
  component.updateNode(0.1);
  component.stopNode();
}

TEST_F(PhantomPythonTest, ScriptClassCanTraverseTheNodeHierarchy) {
  PhLayer root;
  root.setName("Root");
  PhLayer *child = root.createChild("Child");
  child->createChild("Grandchild");

  auto component = std::make_shared<PhLayerComponent>();
  component->setName("Hierarchy Script");
  PhScriptHost::ensure(*component)
      .setScriptAsset(phTestScriptRef(R"PY(
import PhantomEngine
from PhantomEngine.SceneComposite import PhLayerComponent

class Walker(PhLayerComponent):
    def walk(self):

        def check(value, label):
            assert value, label

        node = self.layer
        check(self.layer.name == node.name, "self.layer")
        parent = node.parent
        children = parent.children
        components = node.components
        check(node.type_name == "Layer", "node.type_name")
        check("Layer" in repr(node), "node repr type")
        check("borrowed" in repr(node), "node repr borrowed")
        check(str(node) == repr(node), "node str repr")
        node_dir = dir(node)
        check("parent" in node_dir, "node dir parent")
        check("find_component" in node_dir, "node dir find_component")
        check("is_instance_of" in node_dir, "node dir is_instance_of")
        check("get_property" in node_dir, "node dir get_property")
        check("set_property" in node_dir, "node dir set_property")
        check("call" in node_dir, "node dir call")
        check(node.is_instance_of("Layer"), "node.is_instance_of PhLayer")
        check(node.is_instance_of("Node"), "node.is_instance_of PhNode")
        check(node.is_instance_of("Object"), "node.is_instance_of Object")
        check(not node.is_instance_of("LayerComponent"), "node.is_instance_of not LayerComponent")
        check(not node.is_instance_of("MissingType"), "node.is_instance_of not MissingType")
        check(PhantomEngine.has_property(node, "name"), "node.has_property name")
        check(PhantomEngine.has_property(node, "type_name"), "node.has_property type_name")
        check(PhantomEngine.has_property(node, "parent"), "node.has_property parent")
        check(not PhantomEngine.has_property(node, "missingProperty"), "node.has_property missing")
        check("name" in node, "node __contains__ name")
        check("parent" in node, "node __contains__ parent")
        check("missingProperty" not in node, "node __contains__ missing")
        check("name" in PhantomEngine.property_names(node), "PhantomEngine.property_names(node) name")
        check("type_name" in PhantomEngine.property_names(node), "PhantomEngine.property_names(node) type_name")
        check("parent" in PhantomEngine.property_names(node), "PhantomEngine.property_names(node) parent")
        check("id" in PhantomEngine.property_names(node), "node property_names inherited id")
        check(PhantomEngine.has_method(node, "is_instance_of"), "node.has_method is_instance_of")
        check(PhantomEngine.has_method(node, "find_component"), "node.has_method find_component")
        check(not PhantomEngine.has_method(node, "missingMethod"), "node.has_method missing")
        check(PhantomEngine.has_method(node, "find_child"), "node.has_method find_child")
        check("is_instance_of" in PhantomEngine.method_names(node), "PhantomEngine.method_names(node) is_instance_of")
        check("find_component" in PhantomEngine.method_names(node), "PhantomEngine.method_names(node) find_component")
        check("find_child" in PhantomEngine.method_names("Layer"), "module method_names type find_child")
        check(PhantomEngine.describe_property(node, "parent")["type"] == "Layer", "property type parent")
        find_child = PhantomEngine.describe_method(parent, "find_child")
        check([p["name"] for p in find_child["parameters"]] == ["name", "recursive"], "method parameters find_child")
        check(all(len(p["type"]) > 0 for p in find_child["parameters"]), "method parameter type names find_child")
        check(len(find_child["returnType"]) > 0, "method return find_child")
        check(node.get_property("name") == "Child", "node.get_property name=" + repr(node.get_property("name")))
        check(node["name"] == "Child", "node __getitem__ name")
        check(node.get_property("name") == "Child", "node get_property name")
        check(PhantomEngine.get_property(node, "name") == "Child", "module get_property name")
        node.set_property("tag", "dynamic-tag")
        check(node.tag == "dynamic-tag", "node.tag set_property")
        check(node.get_property("tag") == "dynamic-tag", "node.get_property tag")
        node["tag"] = "getitem-tag"
        check(node.tag == "getitem-tag", "node __setitem__ tag")
        node.set_property("tag", "snake-tag")
        check(node.tag == "snake-tag", "node set_property tag")
        PhantomEngine.set_property(node, "tag", "module-tag")
        check(node.tag == "module-tag", "module set_property tag")
        check(parent.invoke("getChild", [0]).name == "Child", "invoke get_child")
        check(parent.invoke("findChild", ["Grandchild", True]).name == "Grandchild", "invoke find_child")
        check(parent.call("get_child", 0).name == "Child", "call get_child")
        check(parent.call("find_child", "Grandchild", recursive=True).name == "Grandchild", "call find_child")
        check(PhantomEngine.call_method(parent, "find_child", "Grandchild", recursive=True).name == "Grandchild", "module call_method find_child")
        check(node.invoke("setProperty", ["tag", "invoke-tag"]) == True, "invoke set_property")
        check(node.tag == "invoke-tag", "node.tag invoke set_property")
        check(node.invoke("getProperty", ["tag"]) == "invoke-tag", "invoke get_property")
        try:
            node.get_property("missingProperty")
            raise AssertionError("expected missing property failure")
        except RuntimeError as e:
            assert "missingProperty" in str(e)
        try:
            node["missingProperty"]
            raise AssertionError("expected missing __getitem__ failure")
        except RuntimeError as e:
            assert "missingProperty" in str(e)
        try:
            node.call("missingMethod")
            raise AssertionError("expected missing call failure")
        except RuntimeError as e:
            assert "missingMethod" in str(e)
        assert parent.name == "Root"
        assert parent.type_name == "Layer"
        assert parent.child_count == 1
        assert parent.children[0].name == "Child"
        assert parent.get_child(0).name == "Child"
        assert parent.find_child("Child").name == "Child"
        assert parent.find_child("Grandchild") is None
        grandchild_node = parent.find_child("Grandchild", True)
        assert grandchild_node.name == "Grandchild"
        assert len(children) == 1
        assert children[0].name == "Child"
        assert len(components) == 1
        assert node.component_count == 1
        assert node.all_components()[0].name == "Hierarchy Script"
        assert components[0].name == "Hierarchy Script"
        assert node.get_component_shared(0).name == "Hierarchy Script"
        assert node.get_component_shared(1) is None
        script_component = node.find_component("Walker")
        assert script_component.name == "Hierarchy Script"
        assert script_component.type_name == "Walker"
        assert script_component.is_instance_of("Walker")
        assert script_component.is_instance_of("LayerComponent")
        assert script_component.is_instance_of("Node")
        assert script_component.is_instance_of("Object")
        assert not script_component.is_instance_of("Layer")
        assert PhantomEngine.has_property(script_component, "script")
        assert PhantomEngine.has_property(script_component, "layer")
        assert "script" in PhantomEngine.property_names(script_component)
        assert "layer" in PhantomEngine.property_names(script_component)
        assert PhantomEngine.has_method(script_component, "reload_script")
        assert PhantomEngine.has_method(script_component, "is_instance_of")
        assert "reload_script" in dir(script_component)
        assert "layer" in dir(script_component)
        assert "is_instance_of" in dir(script_component)
        assert "reload_script" in PhantomEngine.method_names(script_component)
        assert PhantomEngine.describe_property(script_component, "layer")["type"] == "Layer"
        set_property = PhantomEngine.describe_method(script_component, "set_property")
        assert [p["name"] for p in set_property["parameters"]] == ["name", "value"]
        node_description = PhantomEngine.describe_object(node)
        assert node_description["name"] == "Layer"
        node_description_properties = {p["name"] for p in node_description["properties"]}
        assert "parent" in node_description_properties
        node_all_properties = {p["name"]: p for p in node_description["allProperties"]}
        assert "parent" in node_all_properties
        assert "id" in node_all_properties
        assert node_all_properties["id"]["declaringType"] == "Object"
        node_all_methods = {m["name"]: m for m in node_description["allMethods"]}
        assert "find_component" in node_all_methods
        assert "is_instance_of" in node_all_methods
        assert node_all_methods["is_instance_of"]["declaringType"] == "Object"
        assert PhantomEngine.describe_property(node, "parent")["type"] == "Layer"
        assert PhantomEngine.describe_method(script_component, "reload_script")["name"] == "reload_script"
        # Where the script came from is one property of every object now,
        # rather than five loose fields on a class made to carry them.
        assert "script" in PhantomEngine.property_names(script_component)
        assert node.find_component("LayerComponent").name == "Hierarchy Script"
        assert node.find_component("MissingComponent") is None
        matches = node.find_components("LayerComponent")
        assert len(matches) == 1
        assert matches[0].name == "Hierarchy Script"
        assert parent.find_component_in_children("Walker").name == "Hierarchy Script"
        assert grandchild_node.find_component_in_parent("Walker").name == "Hierarchy Script"
        assert parent.find_component_in_parent("Walker") is None
        return parent.name + "/" + children[0].name + "/" + components[0].name
)PY",
                                      "python"));

  child->addComponent(component);
  ASSERT_TRUE(component->reloadScript())
      << PhScriptHost::ensure(*component).scriptDiagnostic();
  // Calling into a script means the script has to be running, which is what
  // starting the object does; loading one no longer executes anything.
  ASSERT_TRUE(PhScriptHost::ensure(*component).attachScript())
      << PhScriptHost::ensure(*component).scriptDiagnostic();
  EXPECT_EQ(component->invoke("walk").toString(),
            "Root/Child/Hierarchy Script");
}

// A script asset importing another script asset. Neither is on sys.path: the
// import goes through the domain's resolver, which reaches the asset server.
TEST_F(PhantomPythonTest, ScriptAssetsCanImportEachOther) {
  auto *assetServer = PhEngine::instance().findSubsystem<PhAssetServer>();
  auto *resourceServer = PhEngine::instance().findSubsystem<PhResourceServer>();
  ASSERT_NE(assetServer, nullptr);
  ASSERT_NE(resourceServer, nullptr);

  const auto oldAssetsRoot = PhFilePath::assetsRoot();
  const auto root =
      std::filesystem::temp_directory_path() / "PhantomPythonImportTest";
  const auto assets = root / "assets";
  const auto sharedPath = assets / "Shared.py.asset";
  const auto userPath = assets / "Spinner.py.asset";

  std::filesystem::remove_all(root);
  std::filesystem::create_directories(assets);
  PhFilePath::setAssetsRoot(assets);

  ASSERT_TRUE(assetServer->createAsset("ScriptResource",
                                       PhFilePath::toUtf8(sharedPath)));
  ASSERT_TRUE(
      assetServer->createAsset("ScriptResource", PhFilePath::toUtf8(userPath)));

  auto shared = std::dynamic_pointer_cast<PhScriptResource>(
      assetServer->openAsset(PhFilePath::toUtf8(sharedPath)));
  auto user = std::dynamic_pointer_cast<PhScriptResource>(
      assetServer->openAsset(PhFilePath::toUtf8(userPath)));
  ASSERT_TRUE(shared);
  ASSERT_TRUE(user);

  shared->setLanguage("python");
  shared->setSourcePath(PhFilePath::toUtf8(assets / "Shared.py"));
  shared->setText("def bonus(value):\n    return value + 5\n");

  user->setLanguage("python");
  user->setSourcePath(PhFilePath::toUtf8(assets / "Spinner.py"));
  user->setText(R"PY(
from PhantomEngine.SceneComposite import PhLayerComponent
from Shared import bonus

class Importer(PhLayerComponent):
    total = 0.0

    def add(self, value):
        self.total = bonus(value)
        return self.total
)PY");

  PhLayerComponent component;
  PhScriptHost::ensure(component).setScriptAsset(PhRef<PhScriptResource>(user));

  ASSERT_TRUE(component.reloadScript())
      << PhScriptHost::ensure(component).scriptDiagnostic();
  // Calling into a script means the script has to be running, which is what
  // starting the object does; loading one no longer executes anything.
  ASSERT_TRUE(PhScriptHost::ensure(component).attachScript())
      << PhScriptHost::ensure(component).scriptDiagnostic();
  EXPECT_EQ(component.typeName(), "Importer");

  EXPECT_DOUBLE_EQ(component.invoke("add", {PhVariant(int64_t(10))}).toDouble(),
                   15.0);

  PhScriptType::undefine("Importer");
  PhFilePath::setAssetsRoot(oldAssetsRoot);
  std::filesystem::remove_all(root);
}

// Hot reload with the real interpreter: the file changes, the class is
// recompiled, and the object keeps the value the user had set on it.
TEST_F(PhantomPythonTest, EditingAScriptFileReloadsItsObjects) {
  auto *resourceServer = PhEngine::instance().findSubsystem<PhResourceServer>();
  ASSERT_NE(resourceServer, nullptr);

  const auto path =
      std::filesystem::temp_directory_path() / "phantom-python-reload.py";
  const auto write = [&path](const char *code) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << code;
  };

  write(R"PY(
from PhantomEngine.SceneComposite import PhLayerComponent

class Reloadable(PhLayerComponent):
    speed = 1.0
)PY");

  auto script = resourceServer->create<PhScriptResource>("python-reload");
  ASSERT_TRUE(script);
  // loadSource is the reading path; setSourcePath alone only records where the
  // text will come from.
  ASSERT_TRUE(script->loadSource(PhFilePath::toUtf8(path)));
  ASSERT_EQ(script->language(), "python");
  ASSERT_FALSE(script->text().empty());

  PhLayerComponent component;
  PhScriptHost::ensure(component).setScriptAsset(
      PhRef<PhScriptResource>(script));
  ASSERT_TRUE(component.reloadScript())
      << PhScriptHost::ensure(component).scriptDiagnostic();
  EXPECT_EQ(component.typeName(), "Reloadable");
  ASSERT_TRUE(component.setProperty("speed", 12.0));

  write(R"PY(
from PhantomEngine.SceneComposite import PhLayerComponent

class Reloadable(PhLayerComponent):
    speed = 1.0
    radius = 3.0
)PY");
  std::filesystem::last_write_time(
      path,
      std::filesystem::file_time_type::clock::now() + std::chrono::seconds(2));

  size_t reloaded = 0;
  for (int i = 0; i < 50 && reloaded == 0; ++i) {
    scriptingServer->pollWatchedFiles();
    reloaded = scriptingServer->processReloads();
    if (reloaded == 0)
      std::this_thread::sleep_for(std::chrono::milliseconds(50));
  }
  ASSERT_EQ(reloaded, 1u);

  PhTypeInfo *type = PhTypeRegistry::findType("Reloadable");
  ASSERT_NE(type, nullptr);
  EXPECT_NE(type->findProperty("radius"), nullptr);
  EXPECT_DOUBLE_EQ(component.getProperty("speed").toDouble(), 12.0);

  PhScriptType::undefine("Reloadable");
  resourceServer->destroy("python-reload");
  std::filesystem::remove(path);
}

// What a script author actually writes to reach the engine. Pinned as a test
// because it is the first line of every script, and the two halves come from
// different places: classes are bound flat onto PhantomEngine, while modules
// carry the constants and free functions.
TEST_F(PhantomPythonTest, EngineApiIsReachedThroughThePhEngineModule) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

# Classes: flat on PhantomEngine, and also on the module they belong to, so a
# script can say where a name came from.
from PhantomEngine.Scene3d import PhComponent3d, PhNode3d
from PhantomEngine.SceneComposite import PhLayerComponent
from PhantomEngine.Math import PhVector3f
assert PhantomEngine.Math.PhVector3f is PhVector3f
assert PhantomEngine.Math.PhVector3f is PhVector3f
assert PhantomEngine.Scene3d.PhComponent3d is PhComponent3d

# Constants and free functions: on the module that declares them.
assert PhantomEngine.Math.PI > 3.14
assert abs(PhantomEngine.Math.deg2rad(180.0) - PhantomEngine.Math.PI) < 1e-9

# Only its own types, not everything -- the module says something.
assert not hasattr(PhantomEngine.Math, "PhComponent3d")

def _phantom_cleanup(*names):
    for name in names:
        globals().pop(name, None)

_phantom_cleanup(
    "PhComponent3d", "PhLayerComponent", "PhNode3d", "PhVector3f",
    "_phantom_cleanup")
)PY",
                                                     "python");
  ASSERT_TRUE(result.success) << result.diagnostic;
}

// Where an object's script came from, read from a script.
//
// One value on PhObject rather than five fields on a class made to carry them,
// so a script asks the object what it is running the way anything else does.
// A script reading the property that says where it came from -- from inside
// itself, where `self` is an instance of the script's own class rather than of
// the type the binding was generated for.
//
// That is the harder direction. Reading `script` off a plain PhComponent3d only
// needs the property to be bound; reading it off a scripted instance needs the
// lookup to keep walking past the dynamic type to the native base that declares
// it, and a lookup that stopped early would answer None rather than fail.
TEST_F(PhantomPythonTest, AScriptCanReadTheSourceItCameFrom) {
  PhLayerComponent component;
  PhScriptHost::ensure(component).setScriptAsset(phTestScriptRef(R"PY(
from PhantomEngine.SceneComposite import PhLayerComponent

class Prober(PhLayerComponent):
    def probe(self):
        source = self.script
        assert source is not None, "a running script cannot see its own source"
        assert source.empty is False
        assert source.asset.language == "python", source.asset.language
        assert "class Prober" in source.asset.text
        # Empty, and correctly so: this is the source as it was written, and it
        # never named a class -- the file holds one and that is the one that
        # runs. What the object resolved to is a separate question.
        assert source.class_name == "", source.class_name
        return "read"
)PY",
                                                                 "python"));
  ASSERT_TRUE(component.reloadScript())
      << PhScriptHost::ensure(component).scriptDiagnostic();
  ASSERT_TRUE(PhScriptHost::ensure(component).attachScript())
      << PhScriptHost::ensure(component).scriptDiagnostic();

  EXPECT_EQ(component.invoke("probe").toString(), "read");
  // And the class it did resolve to is on the host, which is where the
  // difference between "what was authored" and "what is running" lives.
  EXPECT_EQ(PhScriptHost::ensure(component).scriptClassName(), "Prober");
}

TEST_F(PhantomPythonTest, TheScriptSourceIsReadableFromPython) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

component = PhantomEngine.Scene3d.PhComponent3d()
assert "script" in PhantomEngine.property_names(component)
source = component.script
assert source is not None, "an object could not say where its script came from"
assert source.class_name == "", source.class_name
assert source.empty is True
)PY",
                                                     "python");
  ASSERT_TRUE(result.success) << result.diagnostic;
}

// An agent writes Python that walks from the engine to a scene and edits it.
// The scene runs on its own thread, as in the editor, so every call the script
// makes has to be carried there -- and must neither deadlock on the GIL nor
// wait out a frame each.
TEST_F(PhantomPythonTest, AScriptReachesASceneRunningOnItsOwnThread) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);
  auto scene = std::make_shared<PhScene3d>();
  const std::string path = "scenes/agent-script.scene";
  ASSERT_TRUE(scenes->registerScene(path, scene));
  const std::string sceneId = scenes->getSceneId(path);
  auto runtime = scenes->findRuntimeForSceneId(sceneId);
  ASSERT_NE(runtime, nullptr);
  runtime->setThreaded(true);

  PhToolCatalog catalog;
  catalog.installReflectionTools();
  auto run = [&](const std::string &code) {
    return catalog.call(
        "object_call",
        PhArchive::object({{"subsystem", "ScriptingServer"},
                           {"method", "runString"},
                           {"args", PhArchive::array({code, "python"})}}));
  };

  const auto made = run("from PhantomEngine import PhEngine\n"
                        "scene = PhEngine().get_subsystem('SceneServer')"
                        ".find_scene('" +
                        sceneId +
                        "')\n"
                        "node = scene.create_node('FromScript')\n"
                        "for i in range(50):\n"
                        "    node.name = 'FromScript %d' % i\n"
                        "print('made', node.name)\n"
                        "node.id\n");
  ASSERT_TRUE(made.value("success", false)) << made.toJson();
  EXPECT_NE(made.value("output", std::string()).find("made FromScript 49"),
            std::string::npos)
      << made.toJson();

  std::string childId;
  runtime->runTaskSync([&](PhScene &) {
    for (auto *each : scene->rootNode()->children())
      if (each->name() == "FromScript 49")
        childId = each->id();
  });
  ASSERT_FALSE(childId.empty());
  EXPECT_EQ(made["value"].asString(), childId);

  // What the script defined is there for the next one.
  const auto again = run("node.name\n");
  ASSERT_TRUE(again.value("success", false)) << again.toJson();
  EXPECT_EQ(again["value"].asString(), "FromScript 49");

  const auto broken = run("raise ValueError('no')\n");
  EXPECT_FALSE(broken.value("success", true)) << broken.toJson();

  runtime->setThreaded(false);
  scenes->unregisterScene(path);
}

// A script hears what the engine tells, as the editor does: a signal of a
// subsystem, connected and disconnected by name, its callback given the event.
TEST_F(PhantomPythonTest, AScriptHearsTheEnginesSignals) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine
from PhantomEngine.Command import PhCommandServer

commands = PhantomEngine.PhEngine().get_subsystem(PhCommandServer)
heard = []
listening = commands.history_changed.connect(
    lambda event: heard.append((event.cursor, event.size)))
commands.clear()
assert heard == [(0, 0)], heard

commands.history_changed.disconnect(listening)
commands.clear()
assert len(heard) == 1, heard
)PY",
                                                     "python");
  EXPECT_TRUE(result.success) << result.error << result.diagnostic;
}

// Two scripts in one scene: the first is given the second's component and gets
// the script itself -- what it keeps, what it tells -- in its on_start, though
// it starts before it. The member is of a class declared further down.
TEST_F(PhantomPythonTest, AScriptHearsWhatAnotherTells) {
  const auto script = phTestScriptRef(R"PY(
from __future__ import annotations
from enum import Enum
from PhantomEngine import export, signal
from PhantomEngine.Core import PhSignal
from PhantomEngine.Scene3d import PhComponent3d

class Landing(Enum):
    SOFT = 1
    HARD = 2

class Judge(PhComponent3d):
    jumper: Jumper = None
    others: list[Jumper] = []

    def on_start(self):
        self.heard = []
        self.held = []
        self.bumps = 0
        self.jumper.landed.connect(self.heard.append)
        self.ended = self.jumper.bumped.connect(self.on_bumped)
        self.jumper.judged.connect(self.heard.append)
        # By name it is heard as the engine holds it.
        self.jumper.connect("judged", self.held.append)

    def on_bumped(self):
        self.bumps += 1

    def watch(self, who: Jumper) -> str:
        return type(who).__name__ + who.secret

    def report(self) -> str:
        return f"{self.heard} {self.held} {self.bumps} {self.jumper.secret} {len(self.others)}"

class Jumper(PhComponent3d):
    landed: PhSignal[float] = signal("It came down, this hard.")
    bumped: PhSignal = signal()
    judged: PhSignal[Landing] = signal(description="How it looked.")

    def on_start(self):
        self.secret = "!"

    def jump(self):
        self.landed.emit(2)
        self.bumped.emit()
        self.judged.emit(Landing.HARD)

    def wrong(self) -> bool:
        return self.landed.emit("hard") is None
)PY",
                                      "python");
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
  const PhPropertyInfo *member = judge->typeInfo()->findProperty("jumper");
  ASSERT_NE(member, nullptr) << "declared before the class it names";
  EXPECT_EQ(member->refType(), type);
  ASSERT_NE(judge->typeInfo()->findProperty("others"), nullptr);
  const PhSignalInfo *landed = type->findSignal("landed");
  ASSERT_NE(landed, nullptr);
  EXPECT_EQ(landed->eventType(), PhTypeRegistry::getType<double>());
  EXPECT_EQ(landed->meta(PhMeta::Description), "It came down, this hard.");
  ASSERT_NE(type->findSignal("bumped"), nullptr);
  ASSERT_NE(type->findSignal("bumped")->eventTypeId(), nullptr);
  EXPECT_EQ(*type->findSignal("bumped")->eventTypeId(), typeid(void));
  ASSERT_NE(type->findSignal("judged"), nullptr);
  EXPECT_EQ(type->findSignal("judged")->eventType(),
            PhTypeRegistry::findType("Landing"));
  EXPECT_EQ(type->findSignal("judged")->meta(PhMeta::Description),
            "How it looked.");
  EXPECT_EQ(type->findProperty("landed"), nullptr);

  ASSERT_TRUE(judge->setProperty("jumper", jumper->id()));
  std::vector<double> outside;
  landed->connect(jumper, [&](const void *event) {
    outside.push_back(landed->copyEvent(event).toDouble());
  });

  scene.rootNode()->startNode();
  jumper->invoke("jump");
  EXPECT_EQ(judge->invoke("report").toString(),
            "[2.0, <Landing.HARD: 2>] [2] 1 ! 0");
  EXPECT_EQ(outside, (std::vector<double>{2.0}));

  EXPECT_EQ(judge
                ->invoke("watch", {PhVariant::fromRawPtr(
                                      jumper, &typeid(PhComponent3d))})
                .toString(),
            "Jumper!");

  // Not what the signal carries: told to nobody, and said.
  auto sink = std::make_shared<PhPythonLogProbe>();
  PhLog::addSink(sink);
  jumper->invoke("wrong");
  EXPECT_TRUE(sink->sawLine("Jumper.landed tells double, not string"));
  EXPECT_EQ(outside.size(), 1u);

  scene.rootNode()->stopNode();
}

// What a script declares is heard from outside it too, by whoever holds the
// object, and stays connected while the script is built anew.
TEST_F(PhantomPythonTest, AScriptsSignalOutlivesItsInstance) {
  PhComponent3d component;
  PhScriptHost &host = PhScriptHost::ensure(component);
  host.setScriptAsset(phTestScriptRef(R"PY(
from PhantomEngine import signal
from PhantomEngine.Core import PhSignal
from PhantomEngine.Scene3d import PhComponent3d

class Beating(PhComponent3d):
    ticked: PhSignal[int] = signal()

    def on_start(self):
        self.ticked.emit(7)
)PY",
                                      "python"));
  ASSERT_TRUE(component.reloadScript()) << host.scriptDiagnostic();
  PhScriptContext context;
  context.setValue("ticker",
                   PhVariant::fromRawPtr(&component, &typeid(PhComponent3d)));
  PhScriptResult result = scriptingServer->runStringWithContext(
      "import PhantomEngine\n"
      "PhantomEngine.heard = []\n"
      "ticker.connect('ticked', PhantomEngine.heard.append)\n",
      "python", context);
  ASSERT_TRUE(result.success) << result.error << result.diagnostic;
  component.startNode();
  ASSERT_TRUE(host.reattachScript()) << host.scriptDiagnostic();
  component.stopNode();
  component.startNode();
  result = scriptingServer->runString(
      "import PhantomEngine\n"
      "assert PhantomEngine.heard == [7, 7], PhantomEngine.heard\n"
      "del PhantomEngine.heard\n",
      "python");
  EXPECT_TRUE(result.success) << result.error << result.diagnostic;
  component.stopNode();
}

// A scene object is read and written on its scene's thread, however the script
// spells it: `obj.prop` and `obj['prop']` alike. The attribute once went to
// the object from the script's own thread, racing the scene it belongs to.
TEST_F(PhantomPythonTest, AnAttributeIsReadAndWrittenOnItsScenesThread) {
  auto *scenes = PhEngine::instance().findSubsystem<PhSceneServer>();
  ASSERT_NE(scenes, nullptr);
  auto scene = std::make_shared<PhScene3d>();
  const std::string path = "scenes/attribute-thread.scene";
  ASSERT_TRUE(scenes->registerScene(path, scene));
  const std::string sceneId = scenes->getSceneId(path);
  auto runtime = scenes->findRuntimeForSceneId(sceneId);
  ASSERT_NE(runtime, nullptr);
  runtime->setThreaded(true);

  std::string componentId;
  std::thread::id sceneThread;
  ASSERT_TRUE(runtime->runTaskSync([&](PhScene &) {
    sceneThread = std::this_thread::get_id();
    auto *node =
        scene->rootNode()->addChild(std::make_unique<PhNode3d>("Probe"));
    auto component = std::make_shared<PhThreadProbeComponent>();
    componentId = component->id();
    node->addComponent(component);
  }));

  const auto touchedOn = [&](const std::string &code) {
    gThreadProbeTouchedOn = std::thread::id();
    const PhScriptResult result = scriptingServer->runString(code, "python");
    EXPECT_TRUE(result.success) << code << result.error << result.diagnostic;
    return gThreadProbeTouchedOn.load();
  };
  ASSERT_TRUE(scriptingServer
                  ->runString("from PhantomEngine import PhEngine\n"
                              "probe = PhEngine().get_subsystem('SceneServer')"
                              ".find_scene('" +
                                  sceneId + "').find_object_by_id('" +
                                  componentId + "')\n",
                              "python")
                  .success);
  EXPECT_EQ(touchedOn("probe.probe = 5\n"), sceneThread);
  EXPECT_EQ(touchedOn("assert probe.probe == 5\n"), sceneThread);
  EXPECT_EQ(touchedOn("probe['probe'] = 6\n"), sceneThread);
  EXPECT_EQ(touchedOn("assert probe['probe'] == 6\n"), sceneThread);

  runtime->setThreaded(false);
  scenes->unregisterScene(path);
}

// A script's write to a resource reaches its users as the property panel's
// does: the version moves at the next update. It is not an undo step.
TEST_F(PhantomPythonTest, AScriptsWriteToAResourceReachesItsUsers) {
  auto &engine = PhEngine::instance();
  auto *resources = engine.findSubsystem<PhResourceServer>();
  ASSERT_NE(resources, nullptr);
  resources->destroy("script-written-text");
  auto text = resources->create<PhTextResource>("script-written-text");
  ASSERT_NE(text, nullptr);
  text->load();
  engine.update();
  const uint64_t version = text->version();

  const PhScriptResult result = scriptingServer->runString(
      "import PhantomEngine\n"
      "text = PhantomEngine.PhEngine().get_subsystem('ResourceServer')"
      ".find_by_id('script-written-text')\n"
      "text.text = 'from a script'\n",
      "python");
  ASSERT_TRUE(result.success) << result.error << result.diagnostic;
  engine.update();
  EXPECT_EQ(text->text(), "from a script");
  EXPECT_EQ(text->version(), version + 1);
  resources->destroy("script-written-text");
}
