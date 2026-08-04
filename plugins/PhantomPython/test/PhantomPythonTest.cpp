#include <PhAssetServer.hpp>
#include <PhConsoleServer.hpp>
#include <PhConsoleSession.hpp>
#include <PhEngine.hpp>
#include <PhFilePath.hpp>
#include <PhLog.hpp>
#include <PhNode2d.hpp>
#include <PhObject.hpp>
#include <PhPropertyInfo.hpp>
#include <PhReflection.hpp>
#include <PhResourceServer.hpp>
#include <PhScriptComponent2d.hpp>
#include <PhScriptComponent3d.hpp>
#include <PhScriptInstance.hpp>
#include <PhScriptNode.hpp>
#include <PhScriptResource.hpp>
#include <PhScriptType.hpp>
#include <PhSettingsServer.hpp>
#include <PhTextResource.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>
#include <map>
#include <memory>
#include <mutex>
#include <scripting/PhScriptTypes.hpp>
#include <scripting/PhScriptingServer.hpp>
#include <spdlog/sinks/base_sink.h>
#include <thread>
#include <vector>

namespace {

enum class PhPythonBindingProbeMode { Auto = 0, Manual = 1 };

class PhPythonBindingProbe : public PhObject {
public:
  int mode = static_cast<int>(PhPythonBindingProbeMode::Auto);

  PhPythonBindingProbe() = default;
  explicit PhPythonBindingProbe(int value) : mode(value) {}

  int setMode(int value) {
    mode = value;
    return mode;
  }
};

void registerPythonBindingProbe() {
  static std::once_flag once;
  std::call_once(once, [] {
    PhEnum<PhPythonBindingProbeMode>("PythonBindingProbeMode")
        .value("Auto", PhPythonBindingProbeMode::Auto)
        .value("Manual", PhPythonBindingProbeMode::Manual);

    PhType<PhPythonBindingProbe>("PythonBindingProbe")
        .constructor<>()
        .constructor<int>()
        .params({"mode"})
        .param_meta("mode", "enum", "PythonBindingProbeMode")
        .base_class<PhObject>()
        .property("mode", &PhPythonBindingProbe::mode)
        .meta("enum", "PythonBindingProbeMode")
        .method("setMode", &PhPythonBindingProbe::setMode)
        .params({"mode"})
        .param_meta("mode", "enum", "PythonBindingProbeMode");
  });
}

// Reads what actually reached the log rather than standing in for it.
class PhPythonLogProbe : public spdlog::sinks::base_sink<std::mutex> {
public:
  bool sawLine(const std::string &text) {
    std::lock_guard lock(mutex_);
    return std::ranges::find(_lines, text) != _lines.end();
  }

protected:
  void sink_it_(const spdlog::details::log_msg &msg) override {
    _lines.emplace_back(msg.payload.data(), msg.payload.size());
  }
  void flush_() override {}

private:
  std::vector<std::string> _lines;
};

bool waitForDone(PhScriptNode &node) {
  for (int i = 0; i < 300; ++i) {
    node.process();
    auto outs = node.getOutputs();
    if (outs.size() > 6 && outs[6]->value().isValid() &&
        outs[6]->value().toInteger() > 0)
      return true;
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  return false;
}

} // namespace

class PhantomPythonTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    if (!PhEngine::getInstance().initialize()) {
      FAIL() << "Failed to initialize PhantomEngine";
    }
    registerPythonBindingProbe();
  }

  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }

  void SetUp() override {
    scriptingServer = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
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

  // Not through runString: the console captures its own output, so this has to
  // be a call the way a lifecycle hook arrives.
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
      scriptingServer->getSourceTemplate("python", "New Script");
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
  EXPECT_EQ(loaded.classes.front().name, "NewScript");
  EXPECT_EQ(loaded.classes.front().baseTypeName, "Component3d");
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
    void *value = property->defaultValue.getObjectRef().get();
    return value ? property->type->getPropertyValue(value, member).toDouble()
                 : 0.0;
  };

  ASSERT_NE(described.findProperty("vec2"), nullptr);
  EXPECT_EQ(described.findProperty("vec2")->type,
            PhTypeRegistry::getTypeByName("Vector2f"));
  EXPECT_DOUBLE_EQ(valueOf("vec2", "y"), 2.0);
  EXPECT_EQ(described.findProperty("vec3")->type,
            PhTypeRegistry::getTypeByName("Vector3f"));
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
  PhScriptComponent3d host;
  auto instance = domain->instantiate("Valued", &host);
  ASSERT_NE(instance, nullptr);
  const PhVariant live = instance->get("vec2");
  ASSERT_TRUE(live.isValid());
  EXPECT_EQ(PhTypeRegistry::getType(&live.getTypeInfo()),
            PhTypeRegistry::getTypeByName("Vector2f"))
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
    if (!property)
      return std::string("<missing>");
    for (const auto &[key, value] : property->metadata)
      if (key == "enum")
        return value.toString();
    return std::string();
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
  PhEnumInfo *declared = PhTypeRegistry::getEnumInfoByName("Weather");
  ASSERT_NE(declared, nullptr);
  EXPECT_EQ(declared->toString(1), "RAIN");

  PhTypeInfo *forecast = PhTypeRegistry::getTypeByName("Forecast");
  ASSERT_NE(forecast, nullptr);
  ASSERT_NE(forecast->getProperty("today"), nullptr);
  EXPECT_TRUE(forecast->getProperty("today")->hasMetadata("enum"));

  // ...and the second one's member is a plain number rather than a dropdown
  // showing somebody else's names.
  PhTypeInfo *almanac = PhTypeRegistry::getTypeByName("Almanac");
  ASSERT_NE(almanac, nullptr);
  const PhPropertyInfo *clashing = almanac->getProperty("today");
  ASSERT_NE(clashing, nullptr);
  EXPECT_FALSE(clashing->hasMetadata("enum"));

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

  PhTypeInfo *type = PhTypeRegistry::getTypeByName("Referring");
  ASSERT_NE(type, nullptr);

  // An object reference is kept as an id, and says so; that is what gives the
  // row a scene-object picker.
  const PhPropertyInfo *object = type->getProperty("obj");
  ASSERT_NE(object, nullptr) << "the reference was not described";
  EXPECT_EQ(object->getMetadata("ref").toString(), "object");
  EXPECT_EQ(object->getType(), PhTypeRegistry::getType<std::string>());

  // A resource is a reference the engine already has a form for: the resource
  // itself, picked from the assets.
  const PhPropertyInfo *resource = type->getProperty("resource");
  ASSERT_NE(resource, nullptr);
  EXPECT_EQ(resource->getMetadata("refType").toString(), "Resource");
  EXPECT_FALSE(resource->hasMetadata("ref"));

  // ...and a None that names no type is ordinary script state.
  EXPECT_EQ(type->getProperty("nothing"), nullptr);

  PhScriptType::undefine("Referring");
  scriptingServer->unloadModule("python", "reference_probe");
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

  PhTypeInfo *type = PhTypeRegistry::getTypeByName("Held");
  ASSERT_NE(type, nullptr);

  const PhPropertyInfo *marks = type->getProperty("marks");
  ASSERT_NE(marks, nullptr) << "the list was not described";
  EXPECT_TRUE(marks->getType()->isContainer());
  EXPECT_EQ(marks->getMetadata("elementType").toString(), "double");

  // The declared values are there, and a list of engine values holds the
  // values rather than the numbers they were written as.
  const PhScriptProperty *described =
      loaded.classes.front().findProperty("points");
  ASSERT_NE(described, nullptr);
  const auto points = described->defaultValue.getAs<std::vector<PhVariant>>();
  ASSERT_NE(points, nullptr);
  ASSERT_EQ(points->size(), 1u);
  PhTypeInfo *vector = PhTypeRegistry::getTypeByName("Vector2f");
  ASSERT_NE(vector, nullptr);
  void *first = points->front().getObjectRef().get();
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
      vector->getPropertyValue(constructed->front().getObjectRef().get(), "x")
          .toDouble(),
      3.0);

  // A list of references is one, which is what gives the rows a picker. Its
  // elements are ids: a row with nothing picked yet is an empty one, not a
  // null of some other shape the picker could not fill in.
  EXPECT_EQ(type->getProperty("targets")->getMetadata("refElement").toString(),
            "Object");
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
  const PhPropertyInfo *scores = type->getProperty("scores");
  ASSERT_NE(scores, nullptr);
  EXPECT_EQ(scores->getMetadata("elementType").toString(), "double");
  EXPECT_EQ(scores->getMetadata("keyType").toString(), "string");

  // ...and numbers nothing names stay ordinary script state.
  EXPECT_EQ(type->getProperty("loose"), nullptr);

  PhScriptType::undefine("Held");
  scriptingServer->unloadModule("python", "container_probe");
}

// What the class declares is what a fresh component starts with -- including
// the rows of a reference container, which are there for the editor to fill in.
// And it starts with a copy: the default belongs to the class, and the panel
// edits a container in place.
TEST_F(PhantomPythonTest, DeclaredContainersReachEveryComponentSeparately) {
  auto *resourceServer =
      PhEngine::getInstance().getSubsystem<PhResourceServer>();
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

  PhTypeInfo *type = PhTypeRegistry::getTypeByName("Declared");
  ASSERT_NE(type, nullptr);

  PhVariant first = type->create();
  PhVariant second = type->create();
  auto *one = static_cast<PhObject *>(first.getObjectRef().get());
  auto *other = static_cast<PhObject *>(second.getObjectRef().get());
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
  PhTypeInfo *type = PhTypeRegistry::getTypeByName("Hinted");
  ASSERT_NE(type, nullptr);
  const PhPropertyInfo *reflected = type->getProperty("speed");
  ASSERT_NE(reflected, nullptr);
  EXPECT_DOUBLE_EQ(reflected->getMetadata("max").toDouble(), 180.0);
  EXPECT_EQ(reflected->getMetadata("widget").toString(), "slider");
  PhScriptType::undefine("Hinted");
}

// The language-server setting arrives with the plugin, exactly as C#'s does.
// Both languages are configured the same way, and neither leaves a field behind
// in a build that cannot run it.
TEST_F(PhantomPythonTest, ContributesItsOwnLanguageServerSetting) {
  auto *settings = PhEngine::getInstance().getSubsystem<PhSettingsServer>();
  ASSERT_NE(settings, nullptr);

  PhTypeInfo *type = PhTypeRegistry::getTypeByName("PythonEditorSettings");
  ASSERT_NE(type, nullptr) << "the plugin's settings type is not registered";
  EXPECT_NE(settings->getSection(type), nullptr)
      << "the section was never discovered after the plugin loaded";

  EXPECT_EQ(PhSettingsServer::domainOf(type), PhSettingsDomain::Editor);
  EXPECT_EQ(PhSettingsServer::scopeOf(type), PhSettingsScope::User);

  const PhPropertyInfo *command = type->getProperty("languageServer");
  ASSERT_NE(command, nullptr);
  EXPECT_EQ(command->metaString(PhMeta::ScriptLanguageServer), "python");

  // The engine's own scripting settings keep only what holds for every
  // language: a server named there could never be contributed by a plugin.
  PhTypeInfo *shared = PhTypeRegistry::getTypeByName("ScriptEditorSettings");
  if (shared)
    for (size_t i = 0; i < shared->getPropertyCount(); ++i)
      EXPECT_TRUE(shared->getPropertyAt(i)
                      ->metaString(PhMeta::ScriptLanguageServer)
                      .empty())
          << "a language server is still declared outside its plugin: "
          << shared->getPropertyAt(i)->getName();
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

TEST_F(PhantomPythonTest, ImportModule) {
  scriptingServer->runString(R"(
import PhantomEngine
print("SUCCESS: PhantomEngine module imported")
)",
                             "python");
}

TEST_F(PhantomPythonTest, RunStringAutoImportsPhEngineModule) {
  PhScriptResult result = scriptingServer->runString(
      "PhantomEngine.has_type('ConsoleSession')", "python");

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
assert "ConsoleSession" in types
assert PhantomEngine.has_type("ConsoleSession")
assert not PhantomEngine.has_type("__missing_type__")
graph_node_types = PhantomEngine.list_types(base="GraphNode", constructible_only=True,
                                       include_abstract=False)
assert "ScriptNode" in graph_node_types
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

desc = PhantomEngine.describe_type("ConsoleSession")
assert desc["name"] == "ConsoleSession"
assert "Reflected Phantom type" in desc["doc"]
assert desc["singleton"] is False
assert desc["container"] is False
assert desc["containerKind"] is None
assert desc["baseTypes"] == desc["bases"]
assert isinstance(desc["metadata"], dict)
assert len(desc["constructors"]) >= 1
assert "ConsoleSession(" in desc["constructors"][0]["signature"]
assert desc["constructors"][0]["textSignature"].startswith("(")

properties = {p["name"]: p for p in desc["properties"]}
assert "language" in properties
assert "prelude" in properties
assert properties["entries"]["readOnly"] is True
assert "pythonType" in properties["language"]
assert "Reflected" in properties["language"]["doc"], properties["language"]
assert isinstance(properties["language"]["metadata"], dict)

methods = {m["name"]: m for m in desc["methods"]}
assert "submit" in methods
assert "runPrelude" in methods
assert methods["submit"]["static"] is False
assert len(methods["submit"]["parameters"]) == 1
assert methods["submit"]["parameters"][0]["pythonType"] == "str", methods["submit"]
assert "submit(self, code: str)" in methods["submit"]["signature"], methods["submit"]
assert methods["submit"]["textSignature"] == "(self, code)", methods["submit"]
assert "Reflected instance method" in methods["submit"]["doc"], methods["submit"]
assert methods["submit"]["pythonReturnType"] == "ConsoleEntry", methods["submit"]
assert methods["submit"]["declaringType"] == "ConsoleSession"
assert isinstance(methods["submit"]["metadata"], dict)
assert isinstance(methods["submit"]["parameters"][0]["metadata"], dict)

signals = {s["name"]: s for s in desc["signals"]}
assert isinstance(signals, dict)
all_signals = {s["name"]: s for s in desc["allSignals"]}
assert "propertyChanged" in all_signals
assert all_signals["propertyChanged"]["declaringType"] == "Object"
assert "PropertyChangeEvent" in all_signals["propertyChanged"]["eventType"]

all_methods = {m["name"]: m for m in desc["allMethods"]}
assert "submit" in all_methods
assert "isA" in all_methods
assert all_methods["isA"]["declaringType"] == "Object"

all_properties = {p["name"]: p for p in desc["allProperties"]}
assert "language" in all_properties
assert "id" in all_properties
assert all_properties["id"]["declaringType"] == "Object"
assert all_properties["id"]["metadata"]["editorVisible"] is False

session = PhantomEngine.Scripting.PhConsoleSession()
session_repr = repr(session)
assert "ConsoleSession" in session_repr
assert "id=" in session_repr
assert str(session) == session_repr
session_dir = dir(session)
assert "language" in session_dir
assert "submit" in session_dir
assert "isA" in session_dir
assert "property_names" in session_dir
assert "method_names" in session_dir
assert "language" in session.property_names()
assert "id" in session.property_names()
assert "submit" in session.method_names()
assert "isA" in session.method_names()
assert "language" in PhantomEngine.property_names(session)
assert "submit" in PhantomEngine.method_names("ConsoleSession")
object_desc = PhantomEngine.describe_object(session)
assert object_desc["name"] == "ConsoleSession"
assert object_desc["baseTypes"] == object_desc["bases"]
assert isinstance(object_desc["metadata"], dict)
object_methods = {m["name"]: m for m in object_desc["methods"]}
assert "submit" in object_methods

sequential_desc = PhantomEngine.describe_type(properties["entries"]["type"])
assert sequential_desc["container"] is True, sequential_desc
assert sequential_desc["containerKind"] == "sequential", sequential_desc
assert sequential_desc["elementType"] is not None, sequential_desc
assert sequential_desc["pythonElementType"] is not None, sequential_desc
assert "keyType" in sequential_desc
assert "pythonValueType" in sequential_desc

language_property = PhantomEngine.describe_property(session, "language")
assert language_property["name"] == "language"
assert language_property["declaringType"] == "ConsoleSession"
assert language_property["readOnly"] is False
assert "pythonType" in language_property
assert "language:" in language_property["doc"]

submit_method = PhantomEngine.describe_method("ConsoleSession", "submit")
assert submit_method["name"] == "submit"
assert submit_method["declaringType"] == "ConsoleSession"
assert len(submit_method["parameters"]) == 1
assert submit_method["parameters"][0]["name"] == "code"
assert submit_method["signature"] == methods["submit"]["signature"]

base_method = PhantomEngine.describe_method(session, "isA")
assert base_method["name"] == "isA"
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

type_doc = PhantomEngine.Scripting.PhConsoleSession.__doc__
assert "ConsoleSession" in type_doc
assert "submit(code:" in type_doc
assert "language:" in type_doc

method_doc = PhantomEngine.Scripting.PhConsoleSession.submit.__doc__
assert "submit(self, code:" in method_doc
assert "Reflected instance method" in method_doc
assert PhantomEngine.Scripting.PhConsoleSession.submit.__text_signature__ == "(self, code)"

property_doc = PhantomEngine.Scripting.PhConsoleSession.language.__doc__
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
assert scene.typeName == "GraphScene", scene.typeName
node = PhantomEngine.create_object("GraphNode", "Generated Node")
assert node.typeName == "GraphNode", node.typeName
assert node.name == "Generated Node", node.name
configured = PhantomEngine.create_object_with_properties("GraphNode", {
    "name": "Configured Node",
    "width": 256.0,
})
assert configured.typeName == "GraphNode", configured.typeName
assert configured.name == "Configured Node", configured.name
assert configured.width == 256.0, configured.width
constructed = PhantomEngine.create_object_with_properties(
    "GraphNode", {"width": 128.0}, "Constructed Node"
)
assert constructed.name == "Constructed Node", constructed.name
assert constructed.width == 128.0, constructed.width

added = scene.createNode("GraphNode")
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

node = PhantomEngine.SceneGraph.PhGraphNode()
PhantomEngine.set_properties(node, {
    "name": "Bulk Node",
    "width": 320.0,
})
props = PhantomEngine.get_properties(node)
assert props["name"] == "Bulk Node", props
assert props["width"] == 320.0, props
assert props["typeName"] == "GraphNode", props
assert "id" in props
subset = PhantomEngine.get_properties(node, ["name", "width"])
assert subset == {"name": "Bulk Node", "width": 320.0}, subset
tuple_subset = PhantomEngine.get_properties(node, ("name",))
assert tuple_subset == {"name": "Bulk Node"}, tuple_subset

scene = PhantomEngine.SceneGraph.PhGraphScene()
scene_props = PhantomEngine.get_properties(scene)
assert scene_props["loaded"] is False
assert scene_props["sceneState"] == PhantomEngine.Scene.PhSceneState.Stopped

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

method = PhantomEngine.describe_method(probe, "setMode")
parameter = method["parameters"][0]
assert parameter["name"] == "mode"
assert parameter["enumName"] == "PythonBindingProbeMode"
assert parameter["enumValues"]["Manual"] == PhantomEngine.PhPythonBindingProbeMode.Manual

assert probe.setMode("Manual") == PhantomEngine.PhPythonBindingProbeMode.Manual
assert probe.mode == PhantomEngine.PhPythonBindingProbeMode.Manual
assert probe.call("setMode", "Auto") == PhantomEngine.PhPythonBindingProbeMode.Auto
assert probe.mode == PhantomEngine.PhPythonBindingProbeMode.Auto
assert PhantomEngine.call_method(probe, "setMode", mode="Manual") == PhantomEngine.PhPythonBindingProbeMode.Manual
assert probe.mode == PhantomEngine.PhPythonBindingProbeMode.Manual
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, ReflectedObjectReturnIsWrappedWithoutConstruction) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

date = PhantomEngine.Core.PhDateTime.fromUnixSeconds(0)
assert date.__class__.__name__ == "PhDateTime"
assert date.toIso8601().startswith("1970-")

server = PhantomEngine.Scripting.PhConsoleServer()
session = server.createSession("python-return-wrapper-test")
assert session.__class__.__name__ == "PhConsoleSession"
session.language = "python"
session.prompt = "wrapped> "
same_session = server.getSession("python-return-wrapper-test")
assert same_session.__class__.__name__ == "PhConsoleSession"
assert same_session.language == "python"
assert same_session.prompt == "wrapped> "
server.closeSession("python-return-wrapper-test")
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, ReflectedMethodsAcceptKeywordArguments) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

server = PhantomEngine.Scripting.PhConsoleServer()
session = server.createSession(id="python-keyword-args-test")
session.language = "python"

entry = session.submit(code="print('keyword args ok')")
assert entry.success
assert "keyword args ok" in entry.output

same = server.getSession(id="python-keyword-args-test")
assert same.language == "python"

try:
    session.submit(text="bad")
    raise AssertionError("expected keyword failure")
except RuntimeError as e:
    msg = str(e)
    assert "submit" in msg
    assert "unexpected keyword" in msg

server.closeSession(id="python-keyword-args-test")
)PY",
                                                     "python");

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

scripting = PhantomEngine.PhEngine().getSubsystem("ScriptingServer")
assert scripting is not None
assert scripting.hasLanguage("python")
assert scripting.getLanguageForExtension(".py") == "python"
assert scripting.getLanguageForExtension("PYW") == "python"
assert scripting.getLanguageForPath("/tmp/example.py") == "python"
assert scripting.getLanguageForExtension(".missing") == ""
infos = scripting.getRegisteredLanguageInfos()
python_info = next(info for info in infos if info.name == "python")
assert python_info.extension == ".py"

methods = {m["name"]: m for m in PhantomEngine.describe_object(scripting)["methods"]}
assert "getLanguageForExtension" in methods
assert "getLanguageForPath" in methods
assert "getRegisteredLanguageInfos" in methods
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
by_class = engine.getSubsystem(PhSceneServer)
by_name = engine.getSubsystem("SceneServer")
assert by_class is not None
assert type(by_class).__name__ == "PhSceneServer", type(by_class).__name__
# The same subsystem either way.
assert by_class.id == by_name.id
assert engine.getSubsystem(typeName=PhSceneServer).id == by_name.id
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
node = scene.createNode("Named")
made = node.createComponent(PhMeshComponent3d)
assert type(made).__name__ == "PhMeshComponent3d", type(made).__name__
assert node.findComponent(PhMeshComponent3d).id == made.id
# The parameters after the name come along unchanged.
also = node.createComponentWithProperties(PhMeshComponent3d, {})
assert type(also).__name__ == "PhMeshComponent3d", type(also).__name__
)PY",
                                                           "python");
  EXPECT_TRUE(result.success) << result.error << result.diagnostic;
}

TEST_F(PhantomPythonTest, EngineGetsSubsystemByTypeName) {
  auto *resourceServer =
      PhEngine::getInstance().getSubsystem<PhResourceServer>();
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
subsystems = engine.getSubsystemTypeNames()
assert len(subsystems) <= engine.getSubsystemCount()
assert "ResourceServer" in subsystems
assert "AssetServer" in subsystems
for subsystem_name in subsystems:
    assert engine.hasSubsystem(subsystem_name)
    assert engine.getSubsystem(subsystem_name) is not None
assert engine.hasSubsystem("ResourceServer")
assert engine.hasSubsystem("AssetServer")
assert not engine.hasSubsystem("__MissingSubsystem")

resource_server = engine.getSubsystem("ResourceServer")
assert resource_server is not None
assert resource_server.typeName == "ResourceServer"
assert resource_server.isCreated("python-subsystem-script-resource")

resource = resource_server.getById("python-subsystem-script-resource")
assert resource is not None
assert resource.typeName == "ScriptResource"
assert resource.isA("ScriptResource")
assert resource.text == "print('from resource server')"
resource.text = "print('updated through subsystem lookup')"
run_result = resource.run()
assert run_result.success, run_result.diagnostic
assert "updated through subsystem lookup" in run_result.output

asset_server = engine.getSubsystem("AssetServer")
assert asset_server is not None
assert "ScriptResource" in asset_server.availableAssetTypes()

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
  auto *assetServer = PhEngine::getInstance().getSubsystem<PhAssetServer>();
  ASSERT_NE(assetServer, nullptr);

  const auto oldAssetsRoot = PhFilePath::assetsRoot();
  const auto root =
      std::filesystem::temp_directory_path() / "PhantomPythonAssetServerTest";
  const auto assets = root / "assets";
  const auto assetPath = assets / "Scripts" / "python_snapshot.asset";

  std::filesystem::remove_all(root);
  std::filesystem::create_directories(assetPath.parent_path());
  PhFilePath::setAssetsRoot(assets);

  ASSERT_TRUE(assetServer->createAsset("ScriptResource",
                                       PhFilePath::toUtf8(assetPath)));
  const PhAsset *created =
      assetServer->getByPath(PhFilePath::toUtf8(assetPath));
  ASSERT_NE(created, nullptr);

  PhScriptContext context;
  context.setValue("assetPath", PhFilePath::toUtf8(assetPath));
  context.setValue("assetId", created->id);

  PhScriptResult result =
      scriptingServer->runStringWithContext(R"PY(
import PhantomEngine

asset_server = PhantomEngine.PhEngine().getSubsystem("AssetServer")
paths = asset_server.assetPaths()
assert assetPath in paths
typed_paths = asset_server.assetPathsOfType("ScriptResource")
assert assetPath in typed_paths

asset = asset_server.assetByPath(assetPath)
assert asset.isValid()
assert asset.id == assetId
assert asset.type == "ScriptResource"
assert asset.mode == PhantomEngine.Asset.PhAssetMode.Copy
assert asset.originalName == "python_snapshot"

asset_from_id = asset_server.assetById(assetId)
assert asset_from_id.isValid()
assert asset_from_id.source == asset.source

missing = asset_server.assetByPath(assetPath + ".missing")
assert not missing.isValid()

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
  auto *assetServer = PhEngine::getInstance().getSubsystem<PhAssetServer>();
  auto *resourceServer =
      PhEngine::getInstance().getSubsystem<PhResourceServer>();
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
      assetServer->getByPath(PhFilePath::toUtf8(assetPath));
  ASSERT_NE(created, nullptr);

  PhScriptContext context;
  context.setValue("assetPath", PhFilePath::toUtf8(assetPath));
  context.setValue("assetId", created->id);

  PhScriptResult result =
      scriptingServer->runStringWithContext(R"PY(
import PhantomEngine

engine = PhantomEngine.PhEngine()
asset_server = engine.getSubsystem("AssetServer")
resource_server = engine.getSubsystem("ResourceServer")

assert asset_server.openAsset(assetPath)
resource = resource_server.getById(assetId)
assert resource is not None
assert resource.typeName == "ScriptResource"
resource.text = "print('persisted from python asset server')"
resource.language = "python"

run_result = resource.run()
assert run_result.success, run_result.diagnostic
assert "persisted from python asset server" in run_result.output

assert resource.saveSource()
resource_server.destroy(assetId)
assert not resource_server.isCreated(assetId)

assert asset_server.openAssetById(assetId)
reloaded = resource_server.getById(assetId)
assert reloaded is not None
assert reloaded.typeName == "ScriptResource"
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

TEST_F(PhantomPythonTest, ConsoleSessionRunsPython) {
  auto *consoleServer = PhEngine::getInstance().getSubsystem<PhConsoleServer>();
  ASSERT_NE(consoleServer, nullptr);

  const std::string sessionId = "phantom-python-console-test";
  consoleServer->closeSession(sessionId);
  auto session = consoleServer->createSession(sessionId);
  ASSERT_TRUE(session);
  session->setLanguage("python");

  PhConsoleEntry entry =
      session->submit("__phantom_console_value = 6 * 7\n"
                      "result = {'answer': __phantom_console_value, "
                      "'label': 'console'}\n"
                      "print(f'answer {__phantom_console_value}')");

  ASSERT_TRUE(entry.success) << entry.diagnostic;
  EXPECT_EQ(entry.language, "python");
  auto value = entry.value.getAs<std::map<std::string, PhVariant>>();
  ASSERT_TRUE(value);
  EXPECT_EQ(value->at("answer").toInteger(), 42);
  EXPECT_EQ(value->at("label").toString(), "console");
  EXPECT_NE(entry.output.find("answer 42"), std::string::npos);
  EXPECT_TRUE(entry.error.empty());
  EXPECT_TRUE(entry.diagnostic.empty());

  PhConsoleEntry second = session->submit("print(__phantom_console_value)");
  ASSERT_TRUE(second.success) << second.diagnostic;
  EXPECT_FALSE(second.value.isValid());
  EXPECT_NE(second.output.find("42"), std::string::npos);

  PhConsoleEntry expression = session->submit("__phantom_console_value + 1");
  ASSERT_TRUE(expression.success) << expression.diagnostic;
  EXPECT_EQ(expression.value.toInteger(), 43);
  EXPECT_TRUE(expression.output.empty());

  PhConsoleEntry contextual =
      session->submitWithContext("print(label)\nvalue + 1", [&] {
        PhScriptContext context;
        context.setValue("value", int64_t(10));
        context.setValue("label", "contextual");
        return context;
      }());
  ASSERT_TRUE(contextual.success) << contextual.diagnostic;
  EXPECT_EQ(contextual.value.toInteger(), 11);
  EXPECT_NE(contextual.output.find("contextual"), std::string::npos);

  PhConsoleEntry cleanup = session->submit("assert 'value' not in globals()\n"
                                           "assert 'label' not in globals()\n");
  ASSERT_TRUE(cleanup.success) << cleanup.diagnostic;
  EXPECT_EQ(session->entries().size(), 5u);

  const std::string secondSessionId = "phantom-python-console-test-second";
  consoleServer->closeSession(secondSessionId);
  auto secondSession = consoleServer->createSession(secondSessionId);
  ASSERT_TRUE(secondSession);
  secondSession->setLanguage("python");

  PhConsoleEntry isolated = secondSession->submit(R"PY(
try:
    __phantom_console_value
    result = "leaked"
except NameError:
    result = "isolated"
)PY");
  ASSERT_TRUE(isolated.success) << isolated.diagnostic;
  EXPECT_EQ(isolated.value.toString(), "isolated");

  PhConsoleEntry stillPresent = session->submit("__phantom_console_value");
  ASSERT_TRUE(stillPresent.success) << stillPresent.diagnostic;
  EXPECT_EQ(stillPresent.value.toInteger(), 42);

  consoleServer->closeSession(secondSessionId);

  consoleServer->closeSession(sessionId);
  session.reset();
  auto resetSession = consoleServer->createSession(sessionId);
  ASSERT_TRUE(resetSession);
  resetSession->setLanguage("python");
  PhConsoleEntry resetIsolated = resetSession->submit(R"PY(
try:
    __phantom_console_value
    result = "leaked"
except NameError:
    result = "reset"
)PY");
  ASSERT_TRUE(resetIsolated.success) << resetIsolated.diagnostic;
  EXPECT_EQ(resetIsolated.value.toString(), "reset");

  consoleServer->closeSession(sessionId);
}

TEST_F(PhantomPythonTest, ConsoleSessionAutoImportsPhEnginePrelude) {
  auto *consoleServer = PhEngine::getInstance().getSubsystem<PhConsoleServer>();
  ASSERT_NE(consoleServer, nullptr);

  const std::string sessionId = "phantom-python-console-prelude-test";
  consoleServer->closeSession(sessionId);
  auto session = consoleServer->createSession(sessionId);
  ASSERT_TRUE(session);
  session->setLanguage("python");

  PhConsoleEntry entry =
      session->submit("PhantomEngine.has_type('ConsoleSession')");

  ASSERT_TRUE(entry.success) << entry.diagnostic;
  EXPECT_TRUE(entry.value.toBool());
  ASSERT_EQ(session->entries().size(), 1u);
  EXPECT_EQ(session->entries().front().input,
            "PhantomEngine.has_type('ConsoleSession')");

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

  consoleServer->closeSession(sessionId);
}

TEST_F(PhantomPythonTest, ConsoleSessionCompletesPythonSymbols) {
  auto *consoleServer = PhEngine::getInstance().getSubsystem<PhConsoleServer>();
  ASSERT_NE(consoleServer, nullptr);

  const std::string sessionId = "phantom-python-completion-test";
  consoleServer->closeSession(sessionId);
  auto session = consoleServer->createSession(sessionId);
  ASSERT_TRUE(session);
  session->setLanguage("python");

  const std::string code = "PhantomEngine.Scripting.PhConsoleSession.";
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
        return item.text.starts_with("PhantomEngine.PhConsoleSession");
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
        return item.text.starts_with(
            "PhantomEngine.Scripting.PhConsoleSession");
      });
  ASSERT_NE(typeCompletion, scriptingCompletions.items.end());
  EXPECT_EQ(typeCompletion->kind, "type");

  PhConsoleEntry setup =
      session->submit("import PhantomEngine\nsession = "
                      "PhantomEngine.Scripting.PhConsoleSession()");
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
        return item.text.find("session.isA") != std::string::npos;
      }));
  auto isACompletion = std::find_if(
      instanceCompletions.items.begin(), instanceCompletions.items.end(),
      [](const PhScriptCompletion &item) {
        return item.text.find("session.isA") != std::string::npos;
      });
  ASSERT_NE(isACompletion, instanceCompletions.items.end());
  EXPECT_EQ(isACompletion->kind, "method");
  EXPECT_NE(isACompletion->detail.find("isA("), std::string::npos);

  PhConsoleEntry localSymbol =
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

  const std::string otherSessionId = "phantom-python-completion-test-second";
  consoleServer->closeSession(otherSessionId);
  auto otherSession = consoleServer->createSession(otherSessionId);
  ASSERT_TRUE(otherSession);
  otherSession->setLanguage("python");
  PhScriptCompletionResult isolatedCompletions =
      otherSession->complete(localCode, static_cast<int64_t>(localCode.size()));
  ASSERT_TRUE(isolatedCompletions.success) << isolatedCompletions.diagnostic;
  EXPECT_FALSE(std::any_of(
      isolatedCompletions.items.begin(), isolatedCompletions.items.end(),
      [](const PhScriptCompletion &item) {
        return item.text.find("session_local_completion_value") !=
               std::string::npos;
      }));

  consoleServer->closeSession(otherSessionId);
  consoleServer->closeSession(sessionId);
}

TEST_F(PhantomPythonTest, ReflectedConsoleCompletionIsPythonAccessible) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

console = PhantomEngine.Scripting.PhConsoleSession()
code = "PhantomEngine.Scripting.PhConsoleSession."
result = console.complete(code, len(code))
assert result.success
texts = [item.text for item in result.items]
assert any("submit" in text for text in texts)
submit = next(item for item in result.items if "submit" in item.text)
assert "submit(" in submit.detail
assert "code" in submit.detail
assert result.items[0].replacementStart == 0
assert result.items[0].replacementEnd == len(code)

module_code = "PhantomEngine."
module_result = console.complete(module_code, len(module_code))
assert module_result.success
module_item = next(item for item in module_result.items if item.text == "PhantomEngine.Scripting")
assert module_item.kind == "module"
function_item = next(item for item in module_result.items if "PhantomEngine.describe_type" in item.text)
assert function_item.kind == "function"

scripting_code = "PhantomEngine.Scripting."
scripting_result = console.complete(scripting_code, len(scripting_code))
assert scripting_result.success
type_item = next(item for item in scripting_result.items if item.text.startswith("PhantomEngine.Scripting.PhConsoleSession"))
assert type_item.kind == "type"

console.submit("import PhantomEngine\nsession = PhantomEngine.Scripting.PhConsoleSession()")
instance_code = "session."
instance_result = console.complete(instance_code, len(instance_code))
assert instance_result.success
language = next(item for item in instance_result.items if "session.language" in item.text)
assert language.kind == "property"
assert "language:" in language.detail
is_a = next(item for item in instance_result.items if "session.isA" in item.text)
assert is_a.kind == "method"
assert "isA(" in is_a.detail
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, ScriptResourceIsPythonAccessible) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine
import os

assert PhantomEngine.Resource.PhScriptResource.inferLanguageForPath("/tmp/example.py") == "python"
infer_method = PhantomEngine.describe_method("ScriptResource", "inferLanguageForPath")
assert infer_method["static"] is True
assert infer_method["parameters"][0]["name"] == "path"

script = PhantomEngine.Resource.PhScriptResource()
assert script.language == ""
script.language = "python"
assert script.empty
script.text = "print('resource run')"
assert not script.empty
assert script.size == len(script.text)

run_result = script.run()
assert run_result.success, run_result.diagnostic
assert "resource run" in run_result.output

script.text = "PhantomEngine.has_type('ScriptResource')"
auto_import_result = script.run()
assert auto_import_result.success, auto_import_result.diagnostic
assert auto_import_result.value is True

context = PhantomEngine.Scripting.PhScriptContext()
context.setValue("value", 7)
assert context.size == 1
assert context.names() == ["value"]
script.text = "print(value + 5)"
context_result = script.runWithContext(context)
assert context_result.success, context_result.diagnostic
assert "12" in context_result.output
assert context.removeValue("value")
assert context.empty

script.text = "result = value + 8"
dict_context_result = script.runWithContext({"value": 9})
assert dict_context_result.success, dict_context_result.diagnostic
assert dict_context_result.value == 17, dict_context_result.value

script_path = f"/tmp/phantom-script-resource-{os.getpid()}.py"
with open(script_path, "w", encoding="utf-8") as script_file:
    script_file.write("result = 'loaded script resource'\n")
loaded_script = PhantomEngine.Resource.PhScriptResource()
try:
    assert loaded_script.loadSource(script_path)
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
assert "loadSource" in methods
assert "runWithContext" in methods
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
assert text.lineCount == 0
text.text = "hello\npython"
assert not text.empty
assert text.size == len(text.text)
assert text.lineCount == 2
assert text.isA("TextResource")

text_path = f"/tmp/phantom-text-resource-{os.getpid()}.txt"
with open(text_path, "w", encoding="utf-8") as text_file:
    text_file.write("loaded\ntext\nresource")
loaded_text = PhantomEngine.Resource.PhTextResource()
try:
    assert loaded_text.loadSource(text_path)
    assert loaded_text.text == "loaded\ntext\nresource"
    assert loaded_text.lineCount == 3
finally:
    os.remove(text_path)

desc = PhantomEngine.describe_object(text)
properties = {item["name"] for item in desc["allProperties"]}
methods = {item["name"] for item in desc["allMethods"]}
assert "text" in properties
assert "lineCount" in properties
assert "sourcePath" in properties
assert "loadSource" in methods
assert "saveSource" in methods

asset_server = PhantomEngine.PhEngine().getSubsystem("AssetServer")
assert "TextResource" in asset_server.availableAssetTypes()

resource_server = PhantomEngine.PhEngine().getSubsystem("ResourceServer")
resource_server.destroy("python-reflected-text-resource")
created = resource_server.create("TextResource", "python-reflected-text-resource")
assert created is not None
assert created.typeName == "TextResource"
created.text = "from resource server"
assert created.lineCount == 1
assert resource_server.getById("python-reflected-text-resource").text == "from resource server"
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

console = PhantomEngine.Scripting.PhConsoleSession()
console.language = "python"
assert console.language == "python"

entry = console.submit("print('bound method ok')")
assert entry.success
assert "bound method ok" in entry.output
value_entry = console.submit("result = {'x': 5, 'label': 'ok'}")
assert value_entry.success
assert value_entry.value["x"] == 5, value_entry.value
assert value_entry.value["label"] == "ok", value_entry.value
context_entry = console.submitWithContext("result = value * 2", {"value": 4})
assert context_entry.success, context_entry.diagnostic
assert context_entry.value == 8, context_entry.value

try:
    console.submit()
    raise AssertionError("expected argument count failure")
except RuntimeError as e:
    msg = str(e)
    assert "submit" in msg
    assert "expects" in msg

try:
    console.submit(123)
    raise AssertionError("expected type mismatch failure")
except RuntimeError as e:
    msg = str(e)
    assert "submit" in msg
    assert "type mismatch" in msg

try:
    console.language = 123
    raise AssertionError("expected property type mismatch")
except RuntimeError as e:
    msg = str(e)
    assert "language" in msg
    assert "type mismatch" in msg

try:
    PhantomEngine.Scripting.PhConsoleSession(123)
    raise AssertionError("expected constructor failure")
except RuntimeError as e:
    msg = str(e)
    assert "ConsoleSession" in msg
    assert "constructor" in msg
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
  EXPECT_TRUE(result.error.empty());
}

TEST_F(PhantomPythonTest, ScriptNodeRunsPython) {
  PhScriptNode node;
  node.setLanguage("python");
  node.setScript(R"PY(
assert PhantomEngine.has_type("ScriptNode")
assert self.id == node.id, "self/node"
assert node.typeName == "ScriptNode", node.typeName
assert node.name == "Script", node.name
assert input_trigger == "go", repr(input_trigger)
assert inputNames[:3] == ["trigger", "code", "language"], repr(inputNames)
assert inputValues[0] == "go", repr(inputValues)
assert len(inputValues) >= 3, repr(inputValues)
assert len(inputRevisions) >= 3, repr(inputRevisions)
result = inputValues[0] + "-value"
print('hello from script node')
)PY");
  node.start();

  node.getInputs()[0]->setValue("go");

  ASSERT_TRUE(waitForDone(node));
  auto outs = node.getOutputs();
  ASSERT_GT(outs.size(), 5u);
  EXPECT_TRUE(outs[1]->value().toBool()) << outs[4]->value().toString();
  EXPECT_EQ(outs[2]->value().toString(), "go-value");
  EXPECT_NE(outs[3]->value().toString().find("hello from script node"),
            std::string::npos)
      << outs[4]->value().toString();
  EXPECT_TRUE(outs[4]->value().toString().empty());
  EXPECT_TRUE(outs[5]->value().toString().empty())
      << outs[5]->value().toString();

  PhScriptContext context;
  context.setValue("node", &node);
  PhScriptResult reflected = scriptingServer->runStringWithContext(
      R"PY(
assert node.lastSuccess is True
assert node.lastValue == "go-value", node.lastValue
assert "hello from script node" in node.lastOutput
assert node.lastError == ""
assert node.lastDiagnostic == ""
assert len(node.inputs) >= 3
assert len(node.outputs) >= 8
assert len(node.ports) >= len(node.inputs) + len(node.outputs)
trigger = node.findInput("trigger")
value_output = node.findOutput("value")
assert trigger is not None
assert value_output is not None
assert value_output.value == "go-value", value_output.value
assert value_output.revision > 0
assert value_output.node.id == node.id
assert value_output.isOutput()
assert value_output.isData()
assert not value_output.isInput()
assert node.findPortByName("value").id == value_output.id
assert node.findPort(value_output.id).name == "value"
value_output.value = "python-port-write"
assert value_output.value == "python-port-write"
)PY",
      "python", context);
  ASSERT_TRUE(reflected.success) << reflected.diagnostic;
  EXPECT_EQ(node.findOutput("value")->value().toString(), "python-port-write");

  node.stop();
}

TEST_F(PhantomPythonTest, ScriptNodeManualRunApiIsScriptableFromPython) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

node = PhantomEngine.SceneGraph.PhScriptNode()
node.language = "python"
node.script = """
assert self.id == node.id
assert input_trigger == "manual"
result = input_trigger + "-result"
"""
node.findInput("trigger").value = "manual"

run_result = node.run()
assert run_result.success, run_result.diagnostic
assert run_result.value == "manual-result", run_result.value
assert node.lastSuccess is True
assert node.lastResult.value == "manual-result"
assert node.lastValue == "manual-result"
assert node.findOutput("value").value == "manual-result"

inline_result = node.runString("result = node.name + '-inline'")
assert inline_result.success, inline_result.diagnostic
assert inline_result.value == "Script-inline", inline_result.value
assert node.lastOutput == ""
assert node.lastDiagnostic == ""

context = PhantomEngine.Scripting.PhScriptContext()
context.setValue("suffix", "ctx")
context_result = node.runStringWithContext(
    "assert language == 'python'\nresult = node.name + '-' + suffix",
    "python",
    context,
)
assert context_result.success, context_result.diagnostic
assert context_result.value == "Script-ctx", context_result.value
assert node.lastResult.value == "Script-ctx"
assert node.execute()

def _phantom_cleanup(*names):
    for name in names:
        globals().pop(name, None)

_phantom_cleanup(
    "node", "run_result", "inline_result", "context", "context_result",
    "_phantom_cleanup")
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, ScriptNodePublishesPythonCollectionResult) {
  PhScriptNode node;
  node.setLanguage("python");
  node.setScript(R"PY(
result = {
    "trigger": input_trigger,
    "items": [1, "two", 3.5],
    "tuple": ("x", 2),
}
)PY");
  node.start();

  node.getInputs()[0]->setValue("go");

  ASSERT_TRUE(waitForDone(node));
  auto outs = node.getOutputs();
  ASSERT_GT(outs.size(), 5u);
  EXPECT_TRUE(outs[1]->value().toBool()) << outs[5]->value().toString();

  auto value = outs[2]->value().getAs<std::map<std::string, PhVariant>>();
  ASSERT_TRUE(value);
  EXPECT_EQ(value->at("trigger").toString(), "go");

  auto items = value->at("items").getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(items);
  ASSERT_EQ(items->size(), 3u);
  EXPECT_EQ((*items)[0].toInteger(), 1);
  EXPECT_EQ((*items)[1].toString(), "two");
  EXPECT_DOUBLE_EQ((*items)[2].toReal(), 3.5);

  auto tuple = value->at("tuple").getAs<std::vector<PhVariant>>();
  ASSERT_TRUE(tuple);
  ASSERT_EQ(tuple->size(), 2u);
  EXPECT_EQ((*tuple)[0].toString(), "x");
  EXPECT_EQ((*tuple)[1].toInteger(), 2);

  node.stop();
}

TEST_F(PhantomPythonTest, GraphSceneCreatesAndConnectsNodesFromPython) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

scene = PhantomEngine.SceneGraph.PhGraphScene()
tick = scene.createNode("TickNode")
script = scene.createNode("ScriptNode")
assert tick is not None
assert script is not None
assert tick.typeName == "TickNode", tick.typeName
assert script.typeName == "ScriptNode", script.typeName
assert scene.nodeCount == 2
assert len(scene.nodes) == 2
assert len(scene.allNodes) == 2
assert scene.findNode(tick.id).id == tick.id
assert scene.findNodeRecursive(script.id).id == script.id
assert scene.createNode("__missing_node_type__") is None

connection = scene.connectByPortNames(tick, "tick", script, "trigger")
assert connection is not None
assert connection.valid
assert scene.connectionCount == 1
assert len(scene.connections) == 1
assert len(scene.allConnections) == 1
assert scene.findConnection(connection.id).id == connection.id
assert connection.fromPort.name == "tick"
assert connection.toPort.name == "trigger"
assert connection.fromPort.node.id == tick.id
assert connection.toPort.node.id == script.id
assert scene.findPort(connection.fromPortId).id == connection.fromPort.id
assert len(scene.connectionsForNode(script)) == 1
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
script = scene.createNode("ScriptNode")
assert script is not None
assert scene.sceneType == PhantomEngine.Scene.PhSceneType.SceneGraph
assert scene.sceneState == PhantomEngine.Scene.PhSceneState.Stopped
scene_state_property = PhantomEngine.describe_property(scene, "sceneState")
assert scene_state_property["enumName"] == "SceneState"
assert scene_state_property["enumValues"]["Running"] == PhantomEngine.Scene.PhSceneState.Running
scene_type_property = PhantomEngine.describe_property(scene, "sceneType")
assert scene_type_property["enumName"] == "SceneType"
assert scene_type_property["enumValues"]["SceneGraph"] == PhantomEngine.Scene.PhSceneType.SceneGraph
math = scene.createNode("MathNode")
assert math is not None
operation_property = PhantomEngine.describe_property(math, "operation")
assert operation_property["enumName"] == "MathOperation"
assert operation_property["enumValues"]["Multiply"] == PhantomEngine.SceneGraph.PhMathOperation.Multiply
math.operation = "Multiply"
assert math.operation == PhantomEngine.SceneGraph.PhMathOperation.Multiply
math.set_property("operation", "Divide")
assert math.operation == PhantomEngine.SceneGraph.PhMathOperation.Divide
assert scene.loaded is False
assert not scene.isRunning()
assert scene.findObjectById(script.id).id == script.id
assert any(obj.id == script.id for obj in scene.collectObjects())

scene.setRenderTargetSize(640, 480)
assert scene.renderTargetWidth == 640
assert scene.renderTargetHeight == 480
assert scene.getRenderTargetWidth() == 640
assert scene.getRenderTargetHeight() == 480
assert scene.resolvedFps > 0

scene.load()
assert scene.loaded is True
assert scene.isLoaded()
scene.start()
assert scene.isRunning()
assert scene.sceneState == PhantomEngine.Scene.PhSceneState.Running
scene.pause()
assert not scene.isRunning()
assert scene.sceneState == PhantomEngine.Scene.PhSceneState.Paused
scene.step()
scene.resume()
assert scene.sceneState == PhantomEngine.Scene.PhSceneState.Running
scene.update(0.016)
scene.stop()
assert scene.sceneState == PhantomEngine.Scene.PhSceneState.Stopped
scene.unload()
assert scene.loaded is False

assert "start" in scene.method_names()
assert "running" not in scene.property_names()
assert "processNode" in scene.method_names()
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, SceneNodeFactoriesAreScriptableFromPython) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

scene2d = PhantomEngine.Scene2d.PhScene2d()
node2d = scene2d.createNode("Python 2D")
assert node2d.typeName == "Node2d", node2d.typeName
assert node2d.parent.id == scene2d.rootNode.id
child2d = node2d.createChild("Child 2D")
assert child2d.parent.id == node2d.id
component2d = node2d.createComponent("SpriteComponent2d")
assert component2d is not None
assert component2d.typeName == "SpriteComponent2d", component2d.typeName
component2d.flipHorizontal = True
assert component2d.flipHorizontal is True
assert node2d.findComponent("SpriteComponent2d").id == component2d.id
assert scene2d.findObjectById(node2d.id).id == node2d.id
assert scene2d.findObjectById(component2d.id).id == component2d.id
preset2d = scene2d.createNodeWithComponent("SpriteComponent2d")
assert preset2d.name == "Sprite", preset2d.name
assert preset2d.findComponent("SpriteComponent2d") is not None
configured2d = scene2d.createNodeWithComponentProperties(
    "SpriteComponent2d",
    {"flipHorizontal": True},
    "Configured 2D",
)
assert configured2d is not None
configured_component2d = configured2d.findComponent("SpriteComponent2d")
assert configured_component2d.flipHorizontal is True

scene3d = PhantomEngine.Scene3d.PhScene3d()
node3d = scene3d.createNode("Python 3D")
assert node3d.typeName == "Node3d", node3d.typeName
assert node3d.parent.id == scene3d.rootNode.id
child3d = node3d.createChild("Child 3D")
assert child3d.parent.id == node3d.id
component3d = node3d.createComponent("ScriptComponent3d")
assert component3d is not None
assert component3d.typeName == "ScriptComponent3d", component3d.typeName
component3d.scriptLanguage = "python"
assert component3d.scriptLanguage == "python"
assert node3d.findComponent("ScriptComponent3d").id == component3d.id
assert scene3d.findObjectById(node3d.id).id == node3d.id
assert scene3d.findObjectById(component3d.id).id == component3d.id
preset3d = scene3d.createNodeWithComponent("ScriptComponent3d", "Runner")
assert preset3d.name == "Runner", preset3d.name
assert preset3d.findComponent("ScriptComponent3d") is not None
configured3d = scene3d.createNodeWithComponentProperties(
    "ScriptComponent3d",
    {"scriptLanguage": "python", "scriptClass": "Configured"},
    "Configured 3D",
)
assert configured3d is not None
configured_component3d = configured3d.findComponent("ScriptComponent3d")
assert configured_component3d.scriptLanguage == "python"
assert configured_component3d.scriptClass == "Configured"

assert node2d.createComponent("__missing_component__") is None
assert node3d.createComponent("__missing_component__") is None
assert scene2d.createNodeWithComponent("__missing_component__") is None
assert scene3d.createNodeWithComponent("__missing_component__") is None
assert scene2d.createNodeWithComponentProperties(
    "SpriteComponent2d", {"__missing_property__": True}, "Bad 2D"
) is None
assert scene3d.createNodeWithComponentProperties(
    "ScriptComponent3d", {"__missing_property__": True}, "Bad 3D"
) is None
assert "createNode" in scene2d.method_names()
assert "createNode" in scene3d.method_names()
assert "createNodeWithComponent" in scene2d.method_names()
assert "createNodeWithComponent" in scene3d.method_names()
assert "createNodeWithComponentProperties" in scene2d.method_names()
assert "createNodeWithComponentProperties" in scene3d.method_names()
assert "createComponent" in node2d.method_names()
assert "createComponent" in node3d.method_names()
assert "createComponentWithProperties" in node2d.method_names()
assert "createComponentWithProperties" in node3d.method_names()
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, SceneComponentCatalogsAreScriptableFromPython) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

scene2d = PhantomEngine.Scene2d.PhScene2d()
names2d = scene2d.componentTypeNames
assert "SpriteComponent2d" in names2d, names2d
assert names2d == sorted(names2d), names2d
script2d = scene2d.describeComponentType("SpriteComponent2d")
assert script2d["typeName"] == "SpriteComponent2d", script2d
assert script2d["displayName"] == "Sprite", script2d
assert script2d["category"] == "2D", script2d
assert script2d["constructible"] is True, script2d
assert any(prop["name"] == "flipHorizontal" for prop in script2d["properties"]), script2d
catalog2d = scene2d.componentTypeCatalog
assert any(item["typeName"] == "SpriteComponent2d" for item in catalog2d), catalog2d
assert scene2d.describeComponentType("__missing_component__") == {}

scene3d = PhantomEngine.Scene3d.PhScene3d()
names3d = scene3d.getComponentTypeNames()
assert "ScriptComponent3d" in names3d, names3d
assert names3d == sorted(names3d), names3d
script3d = scene3d.describeComponentType("ScriptComponent3d")
assert script3d["typeName"] == "ScriptComponent3d", script3d
assert script3d["displayName"] == "Script", script3d
assert script3d["category"] == "3D", script3d
assert script3d["constructible"] is True, script3d
assert any(prop["name"] == "scriptCode" for prop in script3d["properties"]), script3d
catalog3d = scene3d.getComponentTypeCatalog()
assert any(item["typeName"] == "ScriptComponent3d" for item in catalog3d), catalog3d
assert scene3d.describeComponentType("__missing_component__") == {}
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, GraphSceneListsNodeTypesFromPython) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

scene = PhantomEngine.SceneGraph.PhGraphScene()
names = scene.nodeTypeNames
assert "GraphNode" in names
assert "ScriptNode" in names
assert "TickNode" in names
assert names == sorted(names), names

script = scene.describeNodeType("ScriptNode")
assert script["typeName"] == "ScriptNode"
assert script["category"] == "Scripting"
assert script["inputCount"] >= 3
assert script["outputCount"] >= 8
assert any(
    port["name"] == "value" and port["dataType"] == "any"
    for port in script["outputs"]
), script["outputs"]
assert scene.describeNodeType("__missing_node_type__") == {}

catalog = scene.nodeTypeCatalog
assert len(catalog) >= len(names)
by_name = {item["typeName"]: item for item in catalog}
assert by_name["ScriptNode"]["category"] == "Scripting"
assert any(port["kind"] == "exec" for port in by_name["TickNode"]["outputs"])
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, GraphNodePortsAreEditableFromPython) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

scene = PhantomEngine.SceneGraph.PhGraphScene()
source = scene.createNode("GraphNode")
target = scene.createNode("GraphNode")
source.name = "Source"
target.name = "Target"

out_port = source.addDataOutput("payload", "string")
default_in = target.addDataInput("payload")
exec_in = target.addExecInput("trigger")
exec_out = source.addExecOutput("done")

assert out_port.name == "payload"
assert out_port.dataType == "string"
assert out_port.isOutput()
assert out_port.isData()
assert default_in.dataType == "any"
assert exec_in.isExec()
assert exec_out.isExec()
assert source.outputCount == 2
assert target.inputCount == 2
assert source.portCount == 2
assert target.portCount == 2
assert source.findOutput("payload").id == out_port.id
assert target.findInput("payload").id == default_in.id

connection = scene.connectByPortNames(source, "payload", target, "payload")
assert connection is not None
assert connection.valid
assert scene.connectionCount == 1

assert target.removePortByName("trigger")
assert not target.removePortByName("trigger")
assert target.inputCount == 1
source.removePort(exec_out)
assert source.outputCount == 1
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, GraphScenePortValuesAreScriptableFromPython) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

scene = PhantomEngine.SceneGraph.PhGraphScene()
source = scene.createNode("GraphNode")
target = scene.createNode("GraphNode")
source.addDataOutput("payload", "string")
target.addDataInput("payload", "string")
assert scene.connectByPortNames(source, "payload", target, "payload") is not None

assert scene.setOutputValue(source, "payload", "hello graph")
assert scene.getOutputValue(source, "payload") == "hello graph"
assert scene.setOutputValueByNodeId(source.id, "payload", "hello by id")
assert scene.getOutputValueByNodeId(source.id, "payload") == "hello by id"

output_port = source.findOutput("payload")
assert scene.setPortValueById(output_port.id, "hello by port")
assert scene.getPortValueById(output_port.id) == "hello by port"

scene.process()
assert scene.getInputValue(target, "payload") == "hello by port"
assert scene.getInputValueByNodeId(target.id, "payload") == "hello by port"

assert not scene.setOutputValue(source, "missing", "value")
assert not scene.setInputValueByNodeId("__missing_node__", "payload", "value")
assert scene.getOutputValue(source, "missing") is None
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, GraphSceneProcessUntilIdleRunsAsyncScriptNodes) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import PhantomEngine

scene = PhantomEngine.SceneGraph.PhGraphScene()
script = scene.createNode("ScriptNode")
script.language = "python"
script.script = "result = input_trigger + '-done'"

assert scene.setInputValue(script, "trigger", "go")
ticks = scene.processUntilIdle(64, 1)
assert ticks >= 1, ticks
assert script.lastSuccess is True, script.lastDiagnostic
assert script.lastValue == "go-done", script.lastValue
assert scene.getOutputValue(script, "value") == "go-done"
)PY",
                                                     "python");

  ASSERT_TRUE(result.success) << result.diagnostic;
}

TEST_F(PhantomPythonTest, GraphSceneArchiveRoundTripsFromPython) {
  PhScriptResult result = scriptingServer->runString(R"PY(
import os
import PhantomEngine

scene = PhantomEngine.SceneGraph.PhGraphScene()
source = scene.createNode("GraphNode")
target = scene.createNode("GraphNode")
source.name = "Source"
target.name = "Target"
source.addDataOutput("payload", "string")
target.addDataInput("payload", "string")
connection = scene.connectByPortNames(source, "payload", target, "payload")
assert connection is not None

text = scene.dumpArchive("json")
assert "GraphNode" in text
assert "payload" in text

loaded = PhantomEngine.SceneGraph.PhGraphScene()
assert loaded.loadArchiveText(text, "json")
assert loaded.nodeCount == 2
assert loaded.connectionCount == 1
loaded_source = loaded.findNode(source.id)
assert loaded_source is not None
assert loaded_source.findOutput("payload").dataType == "string"

path = "/tmp/phantom_python_graph.graph"
try:
    assert scene.saveToFile(path)
    file_loaded = PhantomEngine.SceneGraph.PhGraphScene()
    assert file_loaded.loadFromFile(path)
    assert file_loaded.nodeCount == 2
    assert file_loaded.connectionCount == 1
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
  PhScriptComponent2d component;
  component.setName("Before Python");
  component.setScriptMode(PhScriptSourceMode::Embedded);
  component.setScriptLanguage("python");
  component.setScriptCode(R"PY(
from PhantomEngine.Scene2d import PhComponent2d

class Probe(PhComponent2d):
    speed = 2.5
    label = "idle"

    def rename(self):
        assert self.name == "Before Python", self.name
        self.name = "Updated By Python"
        return self.name
)PY");

  ASSERT_TRUE(component.reloadScript()) << component.scriptDiagnostic();
  // Calling into a script means the script has to be running, which is what
  // starting the object does; loading one no longer executes anything.
  ASSERT_TRUE(component.attachScript()) << component.scriptDiagnostic();

  // The user's class *is* the component type, all the way through the generic
  // object API.
  EXPECT_EQ(component.getTypeName(), "Probe");
  EXPECT_TRUE(component.isA("Probe"));
  EXPECT_TRUE(component.isA("Component2d"));

  // Exported members are reflected properties, per instance.
  EXPECT_DOUBLE_EQ(component.getProperty("speed").toDouble(), 2.5);
  EXPECT_EQ(component.getProperty("label").toString(), "idle");
  EXPECT_TRUE(component.setProperty("speed", 9.0));
  EXPECT_DOUBLE_EQ(component.getProperty("speed").toDouble(), 9.0);

  // ...and its methods are reflected methods, with `self` bound to this very
  // component rather than a copy of it.
  const PhVariant renamed = component.invoke("rename");
  EXPECT_EQ(renamed.toString(), "Updated By Python");
  EXPECT_EQ(component.getName(), "Updated By Python");
}

// An enum the script declares becomes a reflected one, so the member gets a
// dropdown instead of a number to guess at -- and the script keeps seeing its
// own member, not the integer the engine stores.
TEST_F(PhantomPythonTest, ScriptEnumsBecomeChoices) {
  PhScriptComponent2d component;
  component.setScriptMode(PhScriptSourceMode::Embedded);
  component.setScriptLanguage("python");
  component.setScriptCode(R"PY(
from enum import Enum
from PhantomEngine.Scene2d import PhComponent2d


class Season(Enum):
    SPRING = 1
    SUMMER = 2
    AUTUMN = 3
    WINTER = 4


class Calendar(PhComponent2d):
    season: Season = Season.AUTUMN

    def named(self):
        return self.season.name
)PY");

  ASSERT_TRUE(component.reloadScript()) << component.scriptDiagnostic();

  PhEnumInfo *declared = PhTypeRegistry::getEnumInfoByName("Season");
  ASSERT_NE(declared, nullptr)
      << "the script's enum did not reach the registry";
  EXPECT_EQ(declared->getValues().size(), 4u);
  EXPECT_EQ(declared->toString(3), "AUTUMN");
  EXPECT_EQ(declared->fromString("WINTER"), 4);

  // Which enum the member holds, said the way a native property says it. This
  // is the whole point: it is what the panel reads to build the dropdown.
  const PhPropertyInfo *property =
      component.getTypeInfo()->getProperty("season");
  ASSERT_NE(property, nullptr);
  EXPECT_EQ(property->getMetadata("enum").toString(), "Season");
  EXPECT_EQ(component.getProperty("season").toInt64(), 3);

  ASSERT_TRUE(component.attachScript()) << component.scriptDiagnostic();
  // The engine stores a number; the script is handed its own member back.
  EXPECT_EQ(component.invoke("named").toString(), "AUTUMN");
  EXPECT_TRUE(component.setProperty("season", int64_t(1)));
  EXPECT_EQ(component.getProperty("season").toInt64(), 1);
  EXPECT_EQ(component.invoke("named").toString(), "SPRING");
}

TEST_F(PhantomPythonTest, ScriptClassCanReachItsOwningNode) {
  PhNode2d node;
  node.setName("Node Before Python");

  auto component = std::make_shared<PhScriptComponent2d>();
  component->setScriptMode(PhScriptSourceMode::Embedded);
  component->setScriptLanguage("python");
  component->setScriptCode(R"PY(
from PhantomEngine.Scene2d import PhComponent2d

class NodeToucher(PhComponent2d):
    def touch(self):
        node = self.node
        assert node is not None
        assert node.name == "Node Before Python", node.name
        node.name = "Node Updated By Python"
        return node.name
)PY");

  node.addComponent(component);
  ASSERT_EQ(component->getNode(), &node);
  ASSERT_TRUE(component->reloadScript()) << component->scriptDiagnostic();
  // Calling into a script means the script has to be running, which is what
  // starting the object does; loading one no longer executes anything.
  ASSERT_TRUE(component->attachScript()) << component->scriptDiagnostic();

  EXPECT_EQ(component->invoke("touch").toString(), "Node Updated By Python");
  EXPECT_EQ(node.getName(), "Node Updated By Python");
}

TEST_F(PhantomPythonTest, ScriptClassLifecycleHooksRun) {
  PhScriptComponent2d component;
  component.setScriptMode(PhScriptSourceMode::Embedded);
  component.setScriptLanguage("python");
  component.setScriptCode(R"PY(
from PhantomEngine.Scene2d import PhComponent2d

class Ticker(PhComponent2d):
    started = 0
    elapsed = 0.0

    def on_start(self):
        self.started = self.started + 1

    def on_update(self, delta):
        self.elapsed = self.elapsed + delta
)PY");

  ASSERT_TRUE(component.reloadScript()) << component.scriptDiagnostic();

  component.start();
  component.update(0.25);
  component.update(0.25);

  EXPECT_EQ(component.getProperty("started").toInteger(), 1);
  EXPECT_DOUBLE_EQ(component.getProperty("elapsed").toDouble(), 0.5);

  component.stop();
}

TEST_F(PhantomPythonTest, ScriptClassSurvivesAReloadWithItsState) {
  PhScriptComponent2d component;
  component.setScriptMode(PhScriptSourceMode::Embedded);
  component.setScriptLanguage("python");
  component.setScriptCode(R"PY(
from PhantomEngine.Scene2d import PhComponent2d

class Keeper(PhComponent2d):
    value = 1.0
)PY");

  ASSERT_TRUE(component.reloadScript()) << component.scriptDiagnostic();
  ASSERT_TRUE(component.setProperty("value", 42.0));

  ASSERT_TRUE(component.reattachScript()) << component.scriptDiagnostic();
  EXPECT_DOUBLE_EQ(component.getProperty("value").toDouble(), 42.0);
}

TEST_F(PhantomPythonTest, ABrokenScriptLeavesTheComponentUsable) {
  PhScriptComponent2d component;
  component.setScriptMode(PhScriptSourceMode::Embedded);
  component.setScriptLanguage("python");
  component.setScriptCode("this is not python\n");

  EXPECT_FALSE(component.reloadScript());
  EXPECT_FALSE(component.scriptDiagnostic().empty());
  // Still a component, still in the scene, just unscripted.
  EXPECT_EQ(component.getTypeName(), "ScriptComponent2d");
  component.start();
  component.update(0.1);
  component.stop();
}

TEST_F(PhantomPythonTest, ScriptClassCanTraverseTheNodeHierarchy) {
  PhNode2d root;
  root.setName("Root");
  PhNode2d child;
  child.setName("Child");
  PhNode2d grandchild;
  grandchild.setName("Grandchild");
  root.addChild(&child);
  child.addChild(&grandchild);

  auto component = std::make_shared<PhScriptComponent2d>();
  component->setName("Hierarchy Script");
  component->setScriptMode(PhScriptSourceMode::Embedded);
  component->setScriptLanguage("python");
  component->setScriptCode(R"PY(
import PhantomEngine
from PhantomEngine.Scene2d import PhComponent2d

class Walker(PhComponent2d):
    def walk(self):

        def check(value, label):
            assert value, label

        node = self.node
        check(self.getNode().name == node.name, "self.getNode")
        parent = node.parent
        children = parent.children
        components = node.components
        check(node.typeName == "Node2d", "node.typeName")
        check("Node2d" in repr(node), "node repr type")
        check("borrowed" in repr(node), "node repr borrowed")
        check(str(node) == repr(node), "node str repr")
        node_dir = dir(node)
        check("parent" in node_dir, "node dir parent")
        check("findComponent" in node_dir, "node dir findComponent")
        check("isA" in node_dir, "node dir isA")
        check("get_property" in node_dir, "node dir get_property")
        check("set_property" in node_dir, "node dir set_property")
        check("call" in node_dir, "node dir call")
        check("property_names" in node_dir, "node dir property_names")
        check("method_names" in node_dir, "node dir method_names")
        check(node.isA("Node2d"), "node.isA PhNode2d")
        check(node.isA("SceneObject"), "node.isA PhSceneObject")
        check(node.isA("Object"), "node.isA Object")
        check(not node.isA("Component2d"), "node.isA not Component2d")
        check(not node.isA("MissingType"), "node.isA not MissingType")
        check(node.hasProperty("name"), "node.hasProperty name")
        check(node.hasProperty("typeName"), "node.hasProperty typeName")
        check(node.hasProperty("parent"), "node.hasProperty parent")
        check(not node.hasProperty("missingProperty"), "node.hasProperty missing")
        check("name" in node, "node __contains__ name")
        check("parent" in node, "node __contains__ parent")
        check("missingProperty" not in node, "node __contains__ missing")
        check("name" in node.propertyNames, "node.propertyNames name")
        check("typeName" in node.propertyNames, "node.propertyNames typeName")
        check("parent" in node.propertyNames, "node.propertyNames parent")
        check("name" in node.property_names(), "node property_names name")
        check("parent" in node.property_names(), "node property_names parent")
        check("id" in node.property_names(), "node property_names inherited id")
        check(node.hasMethod("isA"), "node.hasMethod isA")
        check(node.hasMethod("findComponent"), "node.hasMethod findComponent")
        check(not node.hasMethod("missingMethod"), "node.hasMethod missing")
        check(node.has_property("name"), "node.has_property name")
        check(not node.has_property("missingProperty"), "node.has_property missing")
        check(node.has_method("findChild"), "node.has_method findChild")
        check(not node.has_method("missingMethod"), "node.has_method missing")
        check(PhantomEngine.has_property(node, "name"), "module has_property name")
        check(not PhantomEngine.has_property(node, "missingProperty"), "module has_property missing")
        check(PhantomEngine.has_method(node, "findChild"), "module has_method findChild")
        check(not PhantomEngine.has_method(node, "missingMethod"), "module has_method missing")
        check("isA" in node.methodNames, "node.methodNames isA")
        check("findComponent" in node.methodNames, "node.methodNames findComponent")
        check("isA" in node.method_names(), "node method_names inherited isA")
        check("findComponent" in node.method_names(), "node method_names findComponent")
        check("parent" in PhantomEngine.property_names(node), "module property_names node parent")
        check("findChild" in PhantomEngine.method_names("Node2d"), "module method_names type findChild")
        check(node.getPropertyTypeName("parent") == "Node2d", "node.propertyType parent")
        check(parent.getMethodParameterNames("findChild") == ["name", "recursive"], "method parameters findChild")
        find_child_parameter_types = parent.getMethodParameterTypeNames("findChild")
        check(len(find_child_parameter_types) == 2, "method parameter type count findChild")
        check(all(len(t) > 0 for t in find_child_parameter_types), "method parameter type names findChild")
        check(len(parent.getMethodReturnTypeName("findChild")) > 0, "method return findChild")
        check(node.getProperty("name") == "Child", "node.getProperty name=" + repr(node.getProperty("name")))
        check(node["name"] == "Child", "node __getitem__ name")
        check(node.get_property("name") == "Child", "node get_property name")
        check(PhantomEngine.get_property(node, "name") == "Child", "module get_property name")
        node.setProperty("tag", "dynamic-tag")
        check(node.tag == "dynamic-tag", "node.tag setProperty")
        check(node.getProperty("tag") == "dynamic-tag", "node.getProperty tag")
        node["tag"] = "getitem-tag"
        check(node.tag == "getitem-tag", "node __setitem__ tag")
        node.set_property("tag", "snake-tag")
        check(node.tag == "snake-tag", "node set_property tag")
        PhantomEngine.set_property(node, "tag", "module-tag")
        check(node.tag == "module-tag", "module set_property tag")
        check(parent.invoke("getChildCount") == 1, "invoke getChildCount")
        check(parent.invoke("findChild", ["Grandchild", True]).name == "Grandchild", "invoke findChild")
        check(parent.call("getChildCount") == 1, "call getChildCount")
        check(parent.call("findChild", "Grandchild", recursive=True).name == "Grandchild", "call findChild")
        check(PhantomEngine.call_method(parent, "findChild", "Grandchild", recursive=True).name == "Grandchild", "module call_method findChild")
        check(node.invoke("setProperty", ["tag", "invoke-tag"]) == True, "invoke setProperty")
        check(node.tag == "invoke-tag", "node.tag invoke setProperty")
        check(node.invoke("getProperty", ["tag"]) == "invoke-tag", "invoke getProperty")
        try:
            node.getProperty("missingProperty")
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
        assert parent.typeName == "Node2d"
        assert parent.getChildCount() == 1
        assert parent.childCount == 1
        assert parent.getChildren()[0].name == "Child"
        assert parent.getChild(0).name == "Child"
        assert parent.findChild("Child").name == "Child"
        assert parent.findChild("Grandchild") is None
        grandchild_node = parent.findChild("Grandchild", True)
        assert grandchild_node.name == "Grandchild"
        assert len(children) == 1
        assert children[0].name == "Child"
        assert len(components) == 1
        assert node.getComponentCount() == 1
        assert node.componentCount == 1
        assert node.getAllComponents()[0].name == "Hierarchy Script"
        assert components[0].name == "Hierarchy Script"
        assert node.getComponentShared(0).name == "Hierarchy Script"
        assert node.getComponentShared(1) is None
        script_component = node.findComponent("Walker")
        assert script_component.name == "Hierarchy Script"
        assert script_component.typeName == "Walker"
        assert script_component.isA("Walker")
        assert script_component.isA("ScriptComponent2d")
        assert script_component.isA("Component2d")
        assert script_component.isA("SceneObject")
        assert script_component.isA("Object")
        assert not script_component.isA("Node2d")
        assert script_component.hasProperty("scriptLanguage")
        assert script_component.hasProperty("node")
        assert "scriptLanguage" in script_component.propertyNames
        assert "node" in script_component.propertyNames
        assert script_component.hasMethod("reloadScript")
        assert script_component.hasMethod("isA")
        assert "reloadScript" in dir(script_component)
        assert "node" in dir(script_component)
        assert "isA" in dir(script_component)
        assert "reloadScript" in script_component.methodNames
        assert script_component.getPropertyTypeName("node") == "Node2d"
        assert script_component.getMethodParameterNames("setProperty") == ["name", "value"]
        node_description = PhantomEngine.describe_object(node)
        assert node_description["name"] == "Node2d"
        node_description_properties = {p["name"] for p in node_description["properties"]}
        assert "parent" in node_description_properties
        node_all_properties = {p["name"]: p for p in node_description["allProperties"]}
        assert "parent" in node_all_properties
        assert "id" in node_all_properties
        assert node_all_properties["id"]["declaringType"] == "Object"
        node_all_methods = {m["name"]: m for m in node_description["allMethods"]}
        assert "findComponent" in node_all_methods
        assert "isA" in node_all_methods
        assert node_all_methods["isA"]["declaringType"] == "Object"
        assert PhantomEngine.describe_property(node, "parent")["type"] == "Node2d"
        assert PhantomEngine.describe_method(script_component, "reloadScript")["name"] == "reloadScript"
        assert script_component.getProperty("scriptLanguage") == "python"
        assert script_component["scriptLanguage"] == "python"
        script_component.setProperty("scriptClass", "Walker")
        assert script_component.scriptClass == "Walker"
        script_component["scriptClass"] = ""
        assert script_component.scriptClass == ""
        assert node.findComponent("Component2d").name == "Hierarchy Script"
        assert node.findComponent("MissingComponent") is None
        matches = node.findComponents("Component2d")
        assert len(matches) == 1
        assert matches[0].name == "Hierarchy Script"
        assert parent.findComponentInChildren("Walker").name == "Hierarchy Script"
        assert grandchild_node.findComponentInParent("Walker").name == "Hierarchy Script"
        assert parent.findComponentInParent("Walker") is None
        return parent.name + "/" + children[0].name + "/" + components[0].name
)PY");

  child.addComponent(component);
  ASSERT_TRUE(component->reloadScript()) << component->scriptDiagnostic();
  // Calling into a script means the script has to be running, which is what
  // starting the object does; loading one no longer executes anything.
  ASSERT_TRUE(component->attachScript()) << component->scriptDiagnostic();
  EXPECT_EQ(component->invoke("walk").toString(),
            "Root/Child/Hierarchy Script");
}

// A script asset importing another script asset. Neither is on sys.path: the
// import goes through the domain's resolver, which reaches the asset server.
TEST_F(PhantomPythonTest, ScriptAssetsCanImportEachOther) {
  auto *assetServer = PhEngine::getInstance().getSubsystem<PhAssetServer>();
  auto *resourceServer =
      PhEngine::getInstance().getSubsystem<PhResourceServer>();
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
from PhantomEngine.Scene2d import PhComponent2d
from Shared import bonus

class Importer(PhComponent2d):
    total = 0.0

    def add(self, value):
        self.total = bonus(value)
        return self.total
)PY");

  PhScriptComponent2d component;
  component.setScriptMode(PhScriptSourceMode::Asset);
  component.setScriptAsset(PhSharedRef<PhScriptResource>(user));

  ASSERT_TRUE(component.reloadScript()) << component.scriptDiagnostic();
  // Calling into a script means the script has to be running, which is what
  // starting the object does; loading one no longer executes anything.
  ASSERT_TRUE(component.attachScript()) << component.scriptDiagnostic();
  EXPECT_EQ(component.getTypeName(), "Importer");

  EXPECT_DOUBLE_EQ(component.invoke("add", {PhVariant(int64_t(10))}).toDouble(),
                   15.0);

  PhScriptType::undefine("Importer");
  PhFilePath::setAssetsRoot(oldAssetsRoot);
  std::filesystem::remove_all(root);
}

// Hot reload with the real interpreter: the file changes, the class is
// recompiled, and the object keeps the value the user had set on it.
TEST_F(PhantomPythonTest, EditingAScriptFileReloadsItsObjects) {
  auto *resourceServer =
      PhEngine::getInstance().getSubsystem<PhResourceServer>();
  ASSERT_NE(resourceServer, nullptr);

  const auto path =
      std::filesystem::temp_directory_path() / "phantom-python-reload.py";
  const auto write = [&path](const char *code) {
    std::ofstream file(path, std::ios::binary | std::ios::trunc);
    file << code;
  };

  write(R"PY(
from PhantomEngine.Scene2d import PhComponent2d

class Reloadable(PhComponent2d):
    speed = 1.0
)PY");

  auto script = resourceServer->create<PhScriptResource>("python-reload");
  ASSERT_TRUE(script);
  // loadSource is the reading path; setSourcePath alone only records where the
  // text will come from.
  ASSERT_TRUE(script->loadSource(PhFilePath::toUtf8(path)));
  ASSERT_EQ(script->language(), "python");
  ASSERT_FALSE(script->text().empty());

  PhScriptComponent2d component;
  component.setScriptMode(PhScriptSourceMode::Asset);
  component.setScriptAsset(PhSharedRef<PhScriptResource>(script));
  ASSERT_TRUE(component.reloadScript()) << component.scriptDiagnostic();
  EXPECT_EQ(component.getTypeName(), "Reloadable");
  ASSERT_TRUE(component.setProperty("speed", 12.0));

  write(R"PY(
from PhantomEngine.Scene2d import PhComponent2d

class Reloadable(PhComponent2d):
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

  PhTypeInfo *type = PhTypeRegistry::getTypeByName("Reloadable");
  ASSERT_NE(type, nullptr);
  EXPECT_NE(type->getProperty("radius"), nullptr);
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
from PhantomEngine.Scene2d import PhComponent2d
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
    "PhComponent3d", "PhComponent2d", "PhNode3d", "PhVector3f",
    "_phantom_cleanup")
)PY",
                                                     "python");
  ASSERT_TRUE(result.success) << result.diagnostic;
}
