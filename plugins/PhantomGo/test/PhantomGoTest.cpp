#include <core/PhLog.hpp>
#include <core/PhObject.hpp>
#include <reflection/PhVariant.hpp>
#include <scripting/PhScriptType.hpp>
#include "PhGoProject.hpp"
#include "PhGoTestProject.hpp"

#include <algorithm>
#include <chrono>
#include <cstdlib>
#include <map>
#include <mutex>
#include <thread>
#include <vector>

namespace fs = std::filesystem;

namespace {

// 1-based line of the first occurrence of `needle`.
int lineOf(const std::string &code, const std::string &needle) {
  const size_t at = code.find(needle);
  EXPECT_NE(at, std::string::npos) << needle;
  return 1 +
         static_cast<int>(std::count(code.begin(), code.begin() + at, '\n'));
}

struct LogEntry {
  std::string text;
  std::string file;
  int line = 0;
};

class LogProbe : public PhLog::Sink {
public:
  // Waited for: what a goroutine says comes when it comes.
  LogEntry find(const std::string &needle) {
    for (int i = 0; i < 500; ++i) {
      {
        std::lock_guard lock(_mutex);
        const auto found = std::ranges::find_if(_entries, [&](const auto &e) {
          return e.text.find(needle) != std::string::npos;
        });
        if (found != _entries.end())
          return *found;
      }
      std::this_thread::sleep_for(std::chrono::milliseconds(10));
    }
    ADD_FAILURE() << "nothing logged says " << needle;
    return {};
  }

  void write(const PhLog::Record &record) override {
    std::lock_guard lock(_mutex);
    _entries.push_back(
        {std::string(record.message), std::string(record.file), record.line});
  }

private:
  std::mutex _mutex;
  std::vector<LogEntry> _entries;
};

const PhScriptClass *classNamed(const PhScriptModuleResult &loaded,
                                const std::string &name) {
  const auto found =
      std::ranges::find(loaded.classes, name, &PhScriptClass::name);
  return found == loaded.classes.end() ? nullptr : &*found;
}

} // namespace

class PhantomGoTest : public PhGoTestProject {
protected:
  void SetUp() override {
    PhGoTestProject::SetUp();
    PhLog::addSink(log);
  }

  std::unique_ptr<PhScriptInstance> make(const std::string &className) {
    auto made = domain->instantiate(className, &host);
    EXPECT_NE(made, nullptr) << className;
    return made;
  }

  std::shared_ptr<LogProbe> log = std::make_shared<LogProbe>();
  PhObject host;
};

// The members of what it embeds are its own, from another folder too, and a
// folder may have a name Go would not import.
TEST_F(PhantomGoTest, AClassIsDescribedAsItIsWritten) {
  ASSERT_TRUE(load("shared/mover", R"(package common

import "phantom/engine"

type Mode int

const (
	ModeIdle Mode = iota
	ModeRun
)

type Mover struct {
	engine.Component3d
	// How fast it goes.
	Speed float64 `ph:"export,min=0,max=10,widget='slider'"`
}

// Moves it on.
func (m *Mover) OnUpdate(deltaTime float64) { m.Speed += deltaTime }
)")
                  .success);

  const PhScriptModuleResult loaded =
      load("動き (new)/spin ner", R"(package motion

import (
	"phantom/engine"
	"project/assets/shared"
)

// Spinner turns.
type Spinner struct {
	common.Mover
	Mode    common.Mode        `ph:"export"`
	Target  engine.Node3d      `ph:"export"`
	Names   []string           `ph:"export"`
	Weights map[string]float32 `ph:"export"`
	Untold  int
}

func NewSpinner() *Spinner {
	s := &Spinner{Names: []string{"a", "b"}, Mode: common.ModeRun}
	s.Speed = 4
	return s
}

func (s *Spinner) Find(name string, deep bool) engine.Node3d { return s.Target }

// Not the engine's business.
type helper struct{ Spinner }
)");
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;
  ASSERT_EQ(loaded.classes.size(), 1u);
  const PhScriptClass &spinner = loaded.classes.front();
  EXPECT_EQ(spinner.name, "Spinner");
  EXPECT_EQ(spinner.baseTypeName, "Component3d");
  EXPECT_EQ(spinner.description, "Spinner turns.");
  EXPECT_EQ(spinner.properties.size(), 5u);
  EXPECT_EQ(spinner.findProperty("untold"), nullptr);

  const PhScriptProperty *speed = spinner.findProperty("speed");
  ASSERT_NE(speed, nullptr);
  EXPECT_DOUBLE_EQ(speed->defaultValue.toDouble(), 4);
  std::map<std::string, PhVariant> meta(speed->metadata.begin(),
                                        speed->metadata.end());
  EXPECT_DOUBLE_EQ(meta["max"].toDouble(), 10);
  EXPECT_EQ(meta["widget"].toString(), "slider");
  EXPECT_EQ(meta["description"].toString(), "How fast it goes.");

  const PhScriptProperty *mode = spinner.findProperty("mode");
  ASSERT_NE(mode, nullptr);
  EXPECT_EQ(mode->typeName, "Mode");
  EXPECT_EQ(mode->defaultValue.toInteger(), 1);
  const auto declared =
      std::ranges::find(loaded.enums, "Mode", &PhScriptEnum::name);
  ASSERT_NE(declared, loaded.enums.end());
  ASSERT_EQ(declared->values.size(), 2u);
  EXPECT_EQ(declared->values[1].first, "Run");
  EXPECT_NE(spinner.findProperty("target"), nullptr);
  EXPECT_NE(spinner.findProperty("names"), nullptr);
  EXPECT_NE(spinner.findProperty("weights"), nullptr);

  EXPECT_TRUE(spinner.hasMethod("onUpdate"));
  const auto find =
      std::ranges::find(spinner.methods, "find", &PhScriptMethod::name);
  ASSERT_NE(find, spinner.methods.end());
  ASSERT_EQ(find->parameters.size(), 2u);
  EXPECT_EQ(find->parameters[1].name, "deep");
  ASSERT_NE(find->returnType, nullptr);
}

TEST_F(PhantomGoTest, TheTemplateOfEveryBaseBuilds) {
  std::vector<std::string> names;
  for (const std::string &base : PhScriptType::allowedBaseTypes()) {
    const std::string name = "From " + base;
    const std::string file = "bases/" + base;
    fs::create_directories(folder / "assets" / "bases");
    std::ofstream(folder / "assets" / (file + ".go"))
        << scripting->getSourceTemplate("go", name, base);
    names.push_back("From" + base);
  }
  ASSERT_FALSE(names.empty());
  const PhScriptModuleResult loaded =
      load("last", scripting->getSourceTemplate("go", "Last", "Component3d"));
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;
  EXPECT_NE(classNamed(loaded, "Last"), nullptr);
  for (const std::string &name : names)
    EXPECT_NE(make(name), nullptr);
}

TEST_F(PhantomGoTest, AnErrorNamesItsFileAndLine) {
  const std::string wrong = R"(package motion

import "phantom/engine"

type Wrong struct{ engine.Component3d }

func (w *Wrong) OnStart() {
	var count int = "text"
	_ = count
}
)";
  // Where the compiler is told the file is somewhere else.
  PhScriptModuleResult loaded = load("動き/wrong one", wrong);
  ASSERT_FALSE(loaded.success);
  ASSERT_FALSE(loaded.diagnostics.empty()) << loaded.diagnostic;
  EXPECT_EQ(fs::path(loaded.diagnostics[0].file),
            folder / "assets" / "動き" / "wrong one.go");
  EXPECT_EQ(loaded.diagnostics[0].line, lineOf(wrong, "\"text\""));
  EXPECT_NE(loaded.diagnostics[0].message.find("cannot use"), std::string::npos)
      << loaded.diagnostics[0].message;

  // What does not even parse, and what the generator refuses.
  loaded = load("動き/wrong one", "package motion\n\nfunc {\n");
  ASSERT_FALSE(loaded.diagnostics.empty()) << loaded.diagnostic;
  EXPECT_EQ(loaded.diagnostics[0].line, 3);
  loaded = load("動き/wrong one", R"(package motion

import "phantom/engine"

type Wrong struct {
	*engine.Component3d
	speed float64 `ph:"export"`
}
)");
  ASSERT_EQ(loaded.diagnostics.size(), 2u) << loaded.diagnostic;
  EXPECT_EQ(loaded.diagnostics[0].line, 6);
  EXPECT_EQ(loaded.diagnostics[1].line, 7);

  loaded = load("動き/wrong one", "package motion\n");
  EXPECT_TRUE(loaded.success) << loaded.diagnostic;
}

const std::string kCalled = R"(package scripts

import (
	"errors"
	"fmt"
	"time"

	"phantom"
	"phantom/engine"
)

type Called struct {
	engine.Component3d
	Speed float64        `ph:"export"`
	Names []string       `ph:"export"`
	Sizes map[string]int `ph:"export"`
	Kept  phantom.Object `ph:"export"`
}

func (c *Called) OnUpdate(deltaTime float64) { c.Speed += deltaTime }

func (c *Called) Sum(first int, rest ...float32) float64 {
	sum := float64(first)
	for _, each := range rest {
		sum += float64(each)
	}
	return sum
}

func (c *Called) Fails() (string, error) { return "partly", errors.New("out of luck") }

func (c *Called) Panics() {
	var none *Called
	none.Speed = 1
}

func (c *Called) Prints() { fmt.Println("said by", "go") }

func (c *Called) Who() string { return c.TypeName() }

func (c *Called) Same(other phantom.Object) bool { return c.Is(other) }

func (c *Called) OnStart() {
	running := c.Context()
	phantom.Go(func() {
		<-running.Done()
		fmt.Println("heard the end")
		panic("in a goroutine")
	})
	phantom.Go(func() {
		time.Sleep(time.Millisecond)
	})
}
)";

TEST_F(PhantomGoTest, ValuesCrossBothWays) {
  const PhScriptModuleResult loaded = load("called", kCalled);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;
  const auto made = make("Called");
  ASSERT_NE(made, nullptr);

  EXPECT_TRUE(made->set("speed", PhVariant(int64_t(2))));
  const PhVariant step(0.5);
  made->call("onUpdate", {&step, 1});
  EXPECT_DOUBLE_EQ(made->get("speed").toDouble(), 2.5);
  EXPECT_FALSE(made->set("speed", PhVariant(std::string("fast"))));
  EXPECT_FALSE(made->set("nothing", step));
  EXPECT_FALSE(made->hasMember("nothing"));

  const auto names =
      std::make_shared<std::vector<PhVariant>>(std::vector<PhVariant>{
          PhVariant(std::string("a")), PhVariant(std::string("日本"))});
  EXPECT_TRUE(made->set("names", PhVariant(names)));
  const PhVariant read = made->get("names");
  const auto back = read.getAs<std::vector<PhVariant>>();
  ASSERT_NE(back, nullptr);
  ASSERT_EQ(back->size(), 2u);
  EXPECT_EQ((*back)[1].toString(), "日本");

  const PhVariant numbers[] = {int64_t(1), 0.5, int64_t(2)};
  EXPECT_DOUBLE_EQ(made->call("sum", numbers).toDouble(), 3.5);
  EXPECT_EQ(made->call("who", {}).toString(), "Object");
  EXPECT_TRUE(
      made->call("same", {std::vector<PhVariant>{PhVariant(&host)}}).toBool());
}

TEST_F(PhantomGoTest, WhatGoesWrongIsLoggedWhereItDid) {
  const std::string code = kCalled;
  ASSERT_TRUE(load("called", code).success);
  const auto made = make("Called");
  ASSERT_NE(made, nullptr);
  const fs::path file = folder / "assets" / "called.go";

  EXPECT_EQ(made->call("fails", {}).toString(), "partly");
  LogEntry said = log->find("out of luck");
  EXPECT_EQ(fs::path(said.file), file);
  EXPECT_EQ(said.line, lineOf(code, "Fails()"));

  made->call("panics", {});
  said = log->find("nil pointer");
  EXPECT_EQ(fs::path(said.file), file);
  EXPECT_EQ(said.line, lineOf(code, "none.Speed = 1"));

  made->call("prints", {});
  EXPECT_EQ(log->find("said by").text, "[go] said by go");
  // It goes on working.
  EXPECT_DOUBLE_EQ(made->get("speed").toDouble(), 0);
}

TEST_F(PhantomGoTest, AnExportTheEngineHasNoTypeForIsSaidToBeNone) {
  const std::string code = R"(package scripts

import "phantom/engine"

type Odd struct {
	engine.Component3d
	Done chan int `ph:"export"`
	Fine int      `ph:"export"`
}
)";
  const PhScriptModuleResult loaded = load("odd", code);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;
  const PhScriptClass *odd = classNamed(loaded, "Odd");
  ASSERT_NE(odd, nullptr);
  EXPECT_EQ(odd->properties.size(), 1u);
  EXPECT_EQ(log->find("chan int").line, lineOf(code, "Done"));
}

TEST_F(PhantomGoTest, AGoroutineHearsThatItsScriptStopped) {
  ASSERT_TRUE(load("called", kCalled).success);
  auto made = make("Called");
  ASSERT_NE(made, nullptr);
  made->call("onStart", {});
  // A stop of its own is not needed for it to stop.
  EXPECT_TRUE(made->hasMember("onStop"));
  made->call("onStop", {});
  log->find("heard the end");
  log->find("in a goroutine"); // and the process is still here
}

TEST_F(PhantomGoTest, ARebuildKeepsWhatAScriptHeld) {
  ASSERT_TRUE(load("called", kCalled).success);
  EXPECT_TRUE(domain->takeInstancesInvalidated());
  auto made = make("Called");
  ASSERT_NE(made, nullptr);
  made->set("speed", PhVariant(7.0));
  const auto state = made->captureState();

  std::string code = kCalled;
  const std::string before = "c.Speed += deltaTime";
  code.replace(code.find(before), before.size(), "c.Speed -= deltaTime");
  const PhScriptModuleResult loaded = load("called", code);
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;
  EXPECT_TRUE(domain->takeInstancesInvalidated());

  // The old build still runs while anything of it is held.
  const PhVariant step(1.0);
  made->call("onUpdate", {&step, 1});
  EXPECT_DOUBLE_EQ(made->get("speed").toDouble(), 8);

  made = make("Called");
  ASSERT_NE(made, nullptr);
  made->restoreState(state);
  made->call("onUpdate", {&step, 1});
  EXPECT_DOUBLE_EQ(made->get("speed").toDouble(), 6);
}

TEST_F(PhantomGoTest, AKeptObjectThatWasDestroyedSaysSo) {
  const PhScriptModuleResult loaded = load("keeper", R"(package scripts

import (
	"phantom"
	"phantom/engine"
)

type Keeper struct {
	engine.Component3d
	kept phantom.Object
}

func (k *Keeper) Keep(what phantom.Object) { k.kept = what }
func (k *Keeper) Alive() bool              { return k.kept.IsAlive() }
func (k *Keeper) Name() any                { return k.kept.Get("id") }
)");
  ASSERT_TRUE(loaded.success) << loaded.diagnostic;
  const auto keeper = make("Keeper");
  ASSERT_NE(keeper, nullptr);
  EXPECT_FALSE(keeper->call("alive", {}).toBool());

  auto kept = std::make_unique<PhObject>();
  keeper->call("keep", {std::vector<PhVariant>{PhVariant(kept.get())}});
  EXPECT_TRUE(keeper->call("alive", {}).toBool());
  EXPECT_TRUE(keeper->call("name", {}).isValid());
  kept.reset();
  EXPECT_FALSE(keeper->call("alive", {}).toBool());
  EXPECT_FALSE(keeper->call("name", {}).isValid());
}

// Where nothing builds -- an export -- the library that came with the project
// is of its scripts, wherever the project was built.
TEST_F(PhantomGoTest, ABuildIsKnownForItsSourcesWhereverTheProjectIs) {
  const std::string code = kCalled;
  ASSERT_TRUE(load("called", code).success);
  const PhGoProject here("", folder.string(), "");
  EXPECT_FALSE(here.canBuild());
  EXPECT_TRUE(here.isUpToDate());

  const fs::path moved = folder.string() + "-moved";
  fs::create_directories(moved / ".phantom" / "go");
  fs::copy(folder / "assets", moved / "assets", fs::copy_options::recursive);
  fs::copy(fs::path(here.buildRoot()) / "bin",
           moved / ".phantom" / "go" / "bin", fs::copy_options::recursive);
  const PhGoProject there("", moved.string(), "");
  EXPECT_TRUE(there.prebuiltMatches());
  std::ofstream(moved / "assets" / "called.go") << code << "// changed\n";
  EXPECT_FALSE(there.prebuiltMatches());
  std::error_code ec;
  fs::remove_all(moved, ec);
}
