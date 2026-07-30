#include <PhEngine.hpp>
#include <PhMeta.hpp>
#include <PhPropertyInfo.hpp>
#include <PhScriptClass.hpp>
#include <PhScriptDomain.hpp>
#include <PhScriptInstance.hpp>
#include <PhTypeInfo.hpp>
#include <PhTypeRegistry.hpp>
#include <scripting/PhScriptingServer.hpp>

#include <filesystem>
#include <fstream>
#include <gtest/gtest.h>

namespace fs = std::filesystem;

namespace {

// A project of its own, so a compile here cannot disturb the user's.
fs::path makeProject() {
  const fs::path root =
      fs::temp_directory_path() / "PhantomDotNetTest" /
      std::to_string(::testing::UnitTest::GetInstance()->random_seed());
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

const char *kSpinner = R"(using Phantom;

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
    ASSERT_TRUE(PhEngine::getInstance().initialize());
    projectRoot = makeProject();
    ASSERT_TRUE(
        PhEngine::getInstance().load((projectRoot / "phantom.toml").string()));
  }

  static void TearDownTestSuite() {
    PhEngine::getInstance().finalize();
    std::error_code ec;
    fs::remove_all(projectRoot, ec);
  }

  void SetUp() override {
    scripting = PhEngine::getInstance().getSubsystem<PhScriptingServer>();
    if (!scripting || !scripting->hasLanguage("csharp"))
      GTEST_SKIP() << "C# scripting is not available in this build";
    domain = scripting->domain("csharp");
    ASSERT_NE(domain, nullptr);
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
  PhTypeInfo *type = PhTypeRegistry::getTypeByName("PhScriptResource");
  ASSERT_NE(type, nullptr);
  EXPECT_NE(type->metaString(PhMeta::Extensions).find("cs"), std::string::npos);
  const PhPropertyInfo *sourcePath = type->getProperty("sourcePath");
  ASSERT_NE(sourcePath, nullptr);
  EXPECT_NE(sourcePath->metaString(PhMeta::PathFilter).find("*.cs"),
            std::string::npos);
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
  EXPECT_EQ(declared.baseTypeName, "PhComponent3d");
  // The class has to land in the module of the file that declared it, which is
  // the mapping the debug information supplies.
  EXPECT_EQ(declared.moduleId, "scripts/Spinner");

  ASSERT_NE(declared.findProperty("Speed"), nullptr);
  ASSERT_NE(declared.findProperty("Label"), nullptr);
  EXPECT_EQ(declared.findProperty("Speed")->type,
            PhTypeRegistry::getType<double>());
  EXPECT_TRUE(declared.hasMethod("Advance"));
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

  fs::remove(broken);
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

TEST_F(PhantomDotNetTest, LetsOneScriptReferenceAnother) {
  // The point of compiling the whole asset tree as one assembly: a script names
  // a type from another script without anyone maintaining a project file.
  writeScript(projectRoot / "assets" / "scripts" / "Shared.cs",
              "namespace Scripts { public static class Shared "
              "{ public static double Gain => 3.0; } }\n");

  const char *user = R"(using Phantom;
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
