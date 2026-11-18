#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <core/PhObject.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scripting/PhScriptDomain.hpp>
#include <scripting/PhScriptInstance.hpp>
#include <scripting/PhScriptingServer.hpp>

#include <algorithm>
#include <filesystem>
#include <fstream>
#include <mutex>
#include <random>

#include <gtest/gtest.h>
#include <spdlog/sinks/base_sink.h>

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
class PlaceProbe : public spdlog::sinks::base_sink<std::mutex> {
public:
  struct Entry {
    std::string text;
    std::string file;
    int line = 0;
  };

  std::vector<Entry> entries() {
    std::lock_guard lock(mutex_);
    return _entries;
  }

protected:
  void sink_it_(const spdlog::details::log_msg &msg) override {
    _entries.push_back({std::string(msg.payload.data(), msg.payload.size()),
                        msg.source.filename ? msg.source.filename : "",
                        msg.source.line});
  }
  void flush_() override {}

private:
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
