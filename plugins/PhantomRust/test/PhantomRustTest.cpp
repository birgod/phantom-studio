#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <core/PhObject.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scripting/PhScriptDomain.hpp>
#include <scripting/PhScriptInstance.hpp>
#include <scripting/PhScriptPackageServer.hpp>
#include <scripting/PhScriptingServer.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhRustProject.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>
#include <thread>

#include <gtest/gtest.h>

namespace fs = std::filesystem;

namespace {

// A project of its own, so a compile here cannot disturb the user's -- nor
// another test's: they run as parallel processes, and gtest's seed is the
// clock, which several of them read in the same millisecond.
fs::path makeProject() {
  const fs::path root = fs::temp_directory_path() / "PhantomRustTest" /
                        std::to_string(std::random_device{}());
  fs::remove_all(root);
  fs::create_directories(root / "assets");

  std::ofstream project(root / "phantom.toml");
  project << "[paths]\nassets = 'assets'\n\n"
          << "[phantom]\nname = 'PhantomRustTest'\n";
  return root;
}

void writeScript(const fs::path &path, const std::string &code) {
  fs::create_directories(path.parent_path());
  std::ofstream(path) << code;
}

// 1-based line of the first occurrence of `needle`.
int lineOf(const std::string &code, const std::string &needle) {
  const size_t at = code.find(needle);
  if (at == std::string::npos)
    return 0;
  return 1 +
         static_cast<int>(std::count(code.begin(), code.begin() + at, '\n'));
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

// By path rather than fs::equivalent, which needs both files to still exist.
bool sameFile(const std::string &a, const fs::path &b) {
  std::error_code ec;
  return !a.empty() &&
         fs::weakly_canonical(a, ec) == fs::weakly_canonical(b, ec);
}

} // namespace

class PhantomRustTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    ASSERT_TRUE(PhEngine::getInstance().initialize());
    projectRoot = makeProject();
    ASSERT_NE(PhEngine::getInstance().openProject(projectRoot.string()),
              nullptr);
  }

  static void TearDownTestSuite() {
    PhEngine::getInstance().finalize();
    std::error_code ec;
    fs::remove_all(projectRoot, ec);
  }

  void SetUp() override {
    scripting = PhEngine::getInstance().findSubsystem<PhScriptingServer>();
    // A skip only when the plugin was never built; one that loaded without
    // registering its language is a broken build.
    const bool pluginLoaded =
        PhTypeRegistry::getTypeByName("RustEditorSettings") != nullptr;
    if (!scripting || !scripting->hasLanguage("rust")) {
      ASSERT_FALSE(pluginLoaded) << "the Rust plugin loaded without a language";
      GTEST_SKIP() << "Rust scripting is not available in this build";
    }
    domain = scripting->domain("rust");
    ASSERT_NE(domain, nullptr);
  }

  static fs::path projectRoot;
  PhScriptingServer *scripting = nullptr;
  std::shared_ptr<PhScriptDomain> domain;
};

fs::path PhantomRustTest::projectRoot;

// A build that fails reports each error at the line it is about, in the file
// the author edits -- not as one block of text belonging to no file.
TEST_F(PhantomRustTest, ACompileErrorNamesItsFileAndLine) {
  const fs::path file = projectRoot / "assets" / "scripts" / "broken.rs";
  std::string code =
      scripting->getSourceTemplate("rust", "Broken", "Component3d");
  ASSERT_FALSE(code.empty());
  code += "\nfn not_a_number() -> i32 {\n    \"text\"\n}\n";
  const int errorLine = lineOf(code, "    \"text\"");
  writeScript(file, code);

  PhScriptModuleSource source;
  source.id = "scripts/broken";
  source.path = file.string();
  source.code = code;
  PhScriptModuleResult loaded = domain->loadModule(source);
  // Removed before anything can fail: every script in the tree compiles
  // together, and a broken one left behind fails every later test.
  fs::remove(file);
  domain->unloadModule(source.id);
  ASSERT_FALSE(loaded.success);

  const auto error = std::ranges::find_if(
      loaded.diagnostics, [](const auto &item) { return !item.warning; });
  ASSERT_NE(error, loaded.diagnostics.end()) << "no itemised error in:\n"
                                             << loaded.diagnostic;
  EXPECT_TRUE(sameFile(error->file, file)) << error->file;
  EXPECT_EQ(error->line, errorLine);
  EXPECT_NE(error->message.find("E0308"), std::string::npos) << error->message;
}

// A panic is logged at the line that panicked, so the Log panel can open it.
TEST_F(PhantomRustTest, APanicIsLoggedAtItsLine) {
  auto sink = std::make_shared<PlaceProbe>();
  PhLog::addSink(sink);

  const fs::path file = projectRoot / "assets" / "scripts" / "panicky.rs";
  std::string code =
      scripting->getSourceTemplate("rust", "Panicky", "Component3d");
  const std::string hook = "fn on_start(&mut self) {}";
  const size_t at = code.find(hook);
  ASSERT_NE(at, std::string::npos) << code;
  code.replace(at, hook.size(),
               "fn on_start(&mut self) {\n        panic!(\"boom\");\n    }");
  const int panicLine = lineOf(code, "panic!(");
  writeScript(file, code);

  PhScriptModuleSource source;
  source.id = "scripts/panicky";
  source.path = file.string();
  source.code = code;
  const PhScriptModuleResult loaded = domain->loadModule(source);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;

  PhObject host;
  auto instance = domain->instantiate("Panicky", &host);
  ASSERT_NE(instance, nullptr);
  instance->call("onStart", {});
  instance->call("on_start", {});

  const auto entries = sink->entries();
  const auto panic = std::ranges::find_if(entries, [](const auto &entry) {
    return entry.text.find("boom") != std::string::npos;
  });
  ASSERT_NE(panic, entries.end()) << "the panic was not logged";
  EXPECT_TRUE(sameFile(panic->file, file)) << panic->file;
  EXPECT_EQ(panic->line, panicLine);

  instance.reset();
  fs::remove(file);
  domain->unloadModule(source.id);
}

// A script keeps what it is handed -- here a sibling it looked up, in a plain
// field -- while the scene may delete the object at any time. Kept past its
// end, the object says it is gone and reads as nothing, instead of the script
// reaching freed memory.
TEST_F(PhantomRustTest, AKeptObjectThatWasDestroyedSaysSo) {
  const fs::path file = projectRoot / "assets" / "scripts" / "keeper.rs";
  const std::string code = R"(use phantom_engine::prelude::*;
use phantom_engine::scene3d::Component3d;

#[ph::script(base = Component3d)]
pub struct Keeper {
    #[export]
    pub state: f64,
    kept: Option<phantom::PhObject>,
}

impl Default for Keeper {
    fn default() -> Self {
        Self { state: -1.0, kept: None }
    }
}

#[ph::hooks]
impl Component3d for Keeper {
    fn on_start(&mut self) {
        let parent = phantom::object::host_object()
            .map(|host| host.call("getParent", &[]))
            .and_then(|value| phantom::PhObject::from_value(&value));
        self.kept = parent
            .map(|parent| parent.call(
                "findChild",
                &[phantom::Value::String("Target".into()), phantom::Value::Bool(false)],
            ))
            .and_then(|value| phantom::PhObject::from_value(&value));
    }

    fn on_update(&mut self, _delta_time: f64) {
        self.state = match &self.kept {
            None => -1.0,
            Some(kept) if kept.is_alive() => 1.0,
            // Read anyway: nothing comes back, and nothing is touched.
            Some(kept) if kept.get("name") == phantom::Value::Null => 0.0,
            Some(_) => 2.0,
        };
    }
}
)";
  writeScript(file, code);

  PhScriptModuleSource source;
  source.id = "scripts/keeper";
  source.path = file.string();
  source.code = code;
  const PhScriptModuleResult loaded = domain->loadModule(source);
  if (!loaded.success) {
    fs::remove(file);
    domain->unloadModule(source.id);
  }
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;

  PhScene3d scene;
  PhNode3d *target = scene.getRootNode()->createChild("Target");
  PhNode3d *holder = scene.getRootNode()->createChild("Holder");
  auto instance = domain->instantiate("Keeper", holder);
  const std::vector<PhVariant> frame{PhVariant(0.016)};
  ASSERT_NE(instance, nullptr);
  instance->call("onStart", {});
  instance->call("onUpdate", frame);
  EXPECT_DOUBLE_EQ(instance->get("state").toDouble(), 1.0);

  scene.getRootNode()->takeChild(target);
  instance->call("onUpdate", frame);
  EXPECT_DOUBLE_EQ(instance->get("state").toDouble(), 0.0);

  instance.reset();
  fs::remove(file);
  domain->unloadModule(source.id);
}

// A script hears what the engine tells, through the typed member the generated
// crate gives every signal and through the untyped one -- and a connection
// lasts as long as it is kept: dropped, the handler is not called again.
TEST_F(PhantomRustTest, AScriptHearsTheEnginesSignals) {
  const fs::path file = projectRoot / "assets" / "scripts" / "listener.rs";
  const std::string code = R"(use phantom_engine::prelude::*;
use phantom_engine::command::{PhCommandServer, PhHistoryChangedEvent};
use phantom_engine::scene3d::Component3d;
use std::sync::{Arc, Mutex};

#[ph::script(base = Component3d)]
pub struct Listener {
    #[export]
    pub heard: String,
}

impl Default for Listener {
    fn default() -> Self {
        Self { heard: String::new() }
    }
}

#[ph::hooks]
impl Component3d for Listener {
    fn on_start(&mut self) {
        let Some(commands) = phantom_engine::PhEngine::instance()
            .map(|engine| engine.as_object().call(
                "getSubsystem",
                &[phantom::Value::String("CommandServer".into())],
            ))
            .and_then(|value| PhCommandServer::from_value(&value))
        else {
            self.heard = "no server".into();
            return;
        };
        let heard = Arc::new(Mutex::new(Vec::<String>::new()));
        {
            let sink = heard.clone();
            let typed = commands.history_changed().connect(move |e: PhHistoryChangedEvent| {
                sink.lock().unwrap().push(format!("typed {} {}", e.cursor(), e.size()));
            });
            let sink = heard.clone();
            let untyped = commands.as_object().connect("historyChanged", move |_| {
                sink.lock().unwrap().push("untyped".into());
            });
            commands.clear();
            drop(typed);
            drop(untyped);
        }
        commands.clear();
        // Sorted: a signal promises no order among its handlers.
        let mut all = heard.lock().unwrap().clone();
        all.sort();
        self.heard = all.join(",");
    }
}
)";
  writeScript(file, code);

  PhScriptModuleSource source;
  source.id = "scripts/listener";
  source.path = file.string();
  source.code = code;
  const PhScriptModuleResult loaded = domain->loadModule(source);
  if (!loaded.success) {
    fs::remove(file);
    domain->unloadModule(source.id);
  }
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;

  PhScene3d scene;
  PhNode3d *holder = scene.getRootNode()->createChild("Holder");
  auto instance = domain->instantiate("Listener", holder);
  ASSERT_NE(instance, nullptr);
  instance->call("onStart", {});
  EXPECT_EQ(instance->get("heard").toString(), "typed 0 0,untyped");

  instance.reset();
  fs::remove(file);
  domain->unloadModule(source.id);
}

namespace {

void waitForPackages(PhScriptPackageServer &packages) {
  const auto deadline =
      std::chrono::steady_clock::now() + std::chrono::minutes(3);
  while (packages.busy() && std::chrono::steady_clock::now() < deadline)
    std::this_thread::sleep_for(std::chrono::milliseconds(100));
}

void setRustPackages(std::vector<PhScriptPackage> packages) {
  PhEngine::getInstance().getSubsystem<PhSettingsServer>().setValue(
      PhTypeRegistry::getTypeByName("RustPackageSettings"), "packages",
      PhVariant(
          std::make_shared<std::vector<PhScriptPackage>>(std::move(packages))));
}

} // namespace

// A project lists a crate; cargo fetches and locks it at the project root,
// and the next build -- offline -- compiles it into the scripts' library. A
// crate in the project, so nothing asks crates.io.
TEST_F(PhantomRustTest, AProjectsCrateReachesItsScripts) {
  auto &packages =
      PhEngine::getInstance().getSubsystem<PhScriptPackageServer>();
  const auto languages = packages.languages();
  ASSERT_NE(std::ranges::find(languages, "rust"), languages.end());

  const fs::path script = projectRoot / "assets" / "scripts" / "uses_probe.rs";
  // Whatever happens, the rest of the suite builds this project after.
  struct Restore {
    fs::path script;
    ~Restore() {
      std::error_code error;
      fs::remove(script, error);
      setRustPackages({});
      waitForPackages(
          PhEngine::getInstance().getSubsystem<PhScriptPackageServer>());
    }
  } restore{script};

  writeScript(projectRoot / "probe-crate" / "Cargo.toml",
              "[package]\nname = \"phprobe\"\nversion = \"1.2.0\"\n"
              "edition = \"2021\"\n\n[features]\ndouble = []\n");
  writeScript(projectRoot / "probe-crate" / "src" / "lib.rs",
              "pub fn value() -> f64 {\n"
              "    if cfg!(feature = \"double\") { 84.0 } else { 42.0 }\n"
              "}\n");
  setRustPackages(
      {{.name = "phprobe", .features = {"double"}, .source = "probe-crate"}});
  waitForPackages(packages);
  const PhScriptPackageStatus status = packages.status("rust");
  ASSERT_EQ(status.state, PhScriptPackageState::Ready)
      << status.diagnostic.message << "\n"
      << status.output;
  EXPECT_TRUE(fs::exists(projectRoot / "Cargo.lock"));
  ASSERT_EQ(status.locked.size(), 1u);
  EXPECT_EQ(status.locked[0].name, "phprobe");
  EXPECT_EQ(status.locked[0].version, "1.2.0");

  const std::string code = R"(use phantom_engine::prelude::*;
use phantom_engine::scene3d::Component3d;

#[ph::script(base = Component3d)]
pub struct UsesProbe {
    #[export]
    pub value: f64,
}

impl Default for UsesProbe {
    fn default() -> Self {
        Self { value: phprobe::value() }
    }
}
)";
  writeScript(script, code);
  PhScriptModuleSource source;
  source.id = "scripts/uses_probe";
  source.path = script.string();
  source.code = code;
  const PhScriptModuleResult result = domain->loadModule(source);
  ASSERT_TRUE(result.success) << result.diagnostic;
  ASSERT_EQ(result.classes.size(), 1u);
  const PhScriptProperty *value = result.classes[0].findProperty("value");
  ASSERT_NE(value, nullptr);
  // The feature reached the crate.
  EXPECT_DOUBLE_EQ(value->defaultValue.toDouble(), 84.0);

  // Off the list, the build no longer depends on it.
  ASSERT_TRUE(packages.remove("rust", "phprobe"));
  waitForPackages(packages);
  const PhScriptModuleResult without = domain->loadModule(source);
  EXPECT_FALSE(without.success);
  EXPECT_NE(without.diagnostic.find("phprobe"), std::string::npos)
      << without.diagnostic;
}

#ifndef _WIN32
// rustup's proxy stays on the PATH with no toolchain behind it. Taken for a
// cargo, it fails every build that the project's own library would serve.
TEST_F(PhantomRustTest, ACargoThatDoesNotRunIsNone) {
  const fs::path cargo = projectRoot / "no-toolchain" / "cargo";
  fs::create_directories(cargo.parent_path());
  {
    std::ofstream out(cargo);
    out << "#!/bin/sh\nexit 1\n";
  }
  fs::permissions(cargo, fs::perms::owner_all);
  const PhRustProject project(cargo.string(), projectRoot.string(),
                              PhRustProject::buildRootOf(projectRoot.string()),
                              "");
  EXPECT_FALSE(project.canBuild());
  std::error_code error;
  fs::remove_all(cargo.parent_path(), error);
}
#endif

// A build records what it was made from by content, so where no cargo is --
// an export -- the library that came with the project is known to be of the
// scripts there, wherever the project was built. Another script is not.
TEST_F(PhantomRustTest, ABuildIsKnownForItsSourcesWhereverTheProjectIs) {
  const fs::path file = projectRoot / "assets" / "scripts" / "shipped.rs";
  const std::string code = R"(use phantom_engine::prelude::*;
use phantom_engine::scene3d::Component3d;

#[ph::script(base = Component3d)]
#[derive(Default)]
pub struct Shipped {
    #[export]
    pub speed: f64,
}
)";
  writeScript(file, code);
  PhScriptModuleSource source;
  source.id = "scripts/shipped";
  source.path = file.string();
  source.code = code;
  const PhScriptModuleResult loaded = domain->loadModule(source);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;

  const std::string buildRoot =
      PhRustProject::buildRootOf(projectRoot.string());
  const PhRustProject here("", projectRoot.string(), buildRoot, "");
  EXPECT_FALSE(here.canBuild());
  EXPECT_TRUE(here.prebuiltMatches());
  EXPECT_TRUE(fs::exists(here.prebuiltLibraryPath()));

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
  fs::create_directories(moved / ".phantom" / "rust");
  fs::copy(projectRoot / "assets", moved / "assets",
           fs::copy_options::recursive);
  fs::copy(fs::path(buildRoot) / "bin", moved / ".phantom" / "rust" / "bin",
           fs::copy_options::recursive);
  const PhRustProject there("", moved.string(),
                            PhRustProject::buildRootOf(moved.string()), "");
  EXPECT_TRUE(there.prebuiltMatches());

  writeScript(moved / "assets" / "scripts" / "shipped.rs",
              code + "// changed\n");
  EXPECT_FALSE(there.prebuiltMatches());
  std::error_code error;
  fs::remove_all(moved, error);
  fs::remove(file, error);
}
