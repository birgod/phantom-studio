#include <command/PhCommandServer.hpp>
#include <graph/PhGraph.hpp>
#include <graph/PhGraphNode.hpp>
#include <graph/PhGraphPort.hpp>
#include <os/PhProcess.hpp>
#include <reflection/PhMeta.hpp>
#include <reflection/PhSignalInfo.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <scene/3d/PhComponent3d.hpp>
#include <scene/3d/PhNode3d.hpp>
#include <scene/3d/PhScene3d.hpp>
#include <scripting/PhScriptHost.hpp>
#include "PhGoTestProject.hpp"
#include "PhTestScripts.hpp"

#include <string>

namespace fs = std::filesystem;

// Scripts among the engine's objects, through the API that is generated.
class PhantomGoEngineTest : public PhGoTestProject {
protected:
  PhComponent3d *scripted(PhScene3d &scene, const std::string &className,
                          const PhRef<PhScriptResource> &script) {
    auto *component = dynamic_cast<PhComponent3d *>(
        scene.createNode(className)->createComponent("Component3d"));
    PhScriptHost &host = PhScriptHost::ensure(*component);
    host.setScriptAsset(script);
    host.setScriptClass(className);
    EXPECT_TRUE(component->reloadScript()) << host.scriptDiagnostic();
    return component;
  }
};

TEST_F(PhantomGoEngineTest, TheEnginesMembersAreTyped) {
  PhScene3d scene;
  PhComponent3d *mover = scripted(scene, "Mover",
                                  phTestScriptRef(R"(package scripts

import (
	"fmt"

	"phantom"
	"phantom/engine"
)

type Mover struct{ engine.Component3d }

func (m *Mover) Move() string {
	node := m.Node()
	node.SetPosition(engine.NewVector3f(1, 2, 3))
	child := node.CreateChild("Child")
	child.SetLayer(4)
	child.CreateComponent("CameraComponent3d")

	children := node.Children() // []engine.Node3d
	camera, isCamera := phantom.As[engine.CameraComponent3d](child.Components()[0])
	camera.SetAntiAliasing(engine.CameraAntiAliasingMSAA4x)
	_, isLight := phantom.As[engine.LightSource3d](child.Components()[0])
	_, isVector := phantom.As[engine.Vector3f](child)
	base := camera.Component3d
	none := node.FindChild("Nobody", true)
	return fmt.Sprint(node.Position().Z(), " ", len(children), children[0].Name(), children[0].Layer(),
		" ", isCamera, isLight, isVector, " ", camera.AntiAliasing(), " ", base.TypeName(), " ", none.IsAlive())
}
)",
                                                  "go"));
  mover->startNode();
  EXPECT_EQ(mover->invoke("move").toString(),
            "3 1Child4 true false false MSAA4x CameraComponent3d false");
}

// A connection ends with what stopped, without being told to.
TEST_F(PhantomGoEngineTest, AScriptHearsTheEnginesSignalsUntilItStops) {
  PhScene3d scene;
  PhComponent3d *listener = scripted(scene, "Listener",
                                     phTestScriptRef(R"(package scripts

import (
	"fmt"

	"phantom"
	"phantom/engine"
)

type Listener struct {
	engine.Component3d
	forget func()
}

// Of every one there was.
var heard string

func (l *Listener) Heard() string { return heard }

func (l *Listener) OnStart() {
	commands, _ := phantom.As[engine.CommandServer](engine.EngineInstance().GetSubsystem("CommandServer"))
	commands.HistoryChanged().Connect(l.Context(), func(e engine.HistoryChangedEvent) {
		heard += fmt.Sprint("typed", e.Cursor(), e.Size(), " ")
	})
	l.forget = phantom.SignalOf[any](commands.Object, "historyChanged").Connect(l.Context(), func(any) {
		panic("heard")
	})
}

func (l *Listener) Forget() { l.forget() }
)",
                                                     "go"));
  auto &commands = PhEngine::instance().getSubsystem<PhCommandServer>();
  const auto heard = [&] { return listener->invoke("heard").toString(); };

  listener->startNode();
  commands.clear(); // a panic in the other handler is that one's
  EXPECT_EQ(heard(), "typed0 0 ");
  listener->invoke("forget");
  commands.clear();
  EXPECT_EQ(heard(), "typed0 0 typed0 0 ");
  listener->stopNode();
  commands.clear();

  listener->startNode();
  EXPECT_EQ(heard(), "typed0 0 typed0 0 ");
  commands.clear();
  EXPECT_EQ(heard(), "typed0 0 typed0 0 typed0 0 ");
  listener->stopNode();
}

// One script names another as what it is, and is handed the one that runs.
TEST_F(PhantomGoEngineTest, AScriptIsHandedTheOneItNames) {
  const auto script = phTestScriptRef(R"(package scripts

import (
	"fmt"

	"phantom"
	"phantom/engine"
)

type Judge struct {
	engine.Component3d
	Jumper *Jumper   `ph:"export"`
	Others []*Jumper `ph:"export"`
	heard  string
}

func (j *Judge) OnStart() {
	j.Jumper.Landed.Connect(j.Context(), func(force float64) { j.heard += fmt.Sprint(force, ",") })
	j.Jumper.Bumped.Connect(j.Context(), func(struct{}) { j.heard += "bump," })
}

func (j *Judge) Watch(who *Jumper) string { return who.secret }

func (j *Judge) Report() string { return fmt.Sprint(j.heard, j.Jumper.secret, len(j.Others)) }

type Jumper struct {
	engine.Component3d
	// It came down, this hard.
	Landed phantom.Signal[float64]
	Bumped phantom.Signal[struct{}]
	secret string
}

func (j *Jumper) Jump() {
	j.secret = "jumped"
	j.Landed.Emit(2.5)
	j.Bumped.Emit(struct{}{})
}
)",
                                      "go");
  PhScene3d scene;
  PhComponent3d *judge = scripted(scene, "Judge", script);
  PhComponent3d *jumper = scripted(scene, "Jumper", script);

  PhTypeInfo *type = PhTypeRegistry::findType("Jumper");
  ASSERT_NE(type, nullptr);
  const PhSignalInfo *landed = type->findSignal("landed");
  ASSERT_NE(landed, nullptr);
  EXPECT_EQ(landed->eventType(), PhTypeRegistry::getType<double>());
  EXPECT_EQ(landed->meta(PhMeta::Description), "It came down, this hard.");
  ASSERT_NE(type->findSignal("bumped"), nullptr);
  ASSERT_NE(type->findSignal("bumped")->eventTypeId(), nullptr);
  EXPECT_EQ(*type->findSignal("bumped")->eventTypeId(), typeid(void));

  ASSERT_TRUE(judge->setProperty("jumper", jumper->id()));
  ASSERT_TRUE(judge->setProperty(
      "others", std::make_shared<std::vector<PhVariant>>(
                    std::vector<PhVariant>{PhVariant(jumper->id())})));
  jumper->startNode();
  judge->startNode();
  jumper->invoke("jump");
  EXPECT_EQ(judge->invoke("report").toString(), "2.5,bump,jumped1");
  EXPECT_EQ(judge->invoke("watch", {PhVariant(static_cast<PhObject *>(jumper))})
                .toString(),
            "jumped");

  // Built anew, it is the new one that is named.
  ASSERT_TRUE(PhScriptHost::ensure(*jumper).attachScript());
  EXPECT_EQ(judge->invoke("report").toString(), "2.5,bump,1");
  judge->stopNode();
  jumper->stopNode();
}

TEST_F(PhantomGoEngineTest, AGraphNodesPinsAreItsFields) {
  const auto script = phTestScriptRef(R"(package scripts

import (
	"phantom"
	"phantom/engine"
)

type Scale struct {
	engine.GraphNode
	Value  float64      `ph:"input"`
	By     float64      `ph:"input"`
	Any    any          `ph:"input"`
	Result float64      `ph:"output"`
	Go     phantom.Exec `ph:"input"`
	Done   phantom.Exec `ph:"output"`
}

func NewScale() *Scale { return &Scale{By: 2} }

func (s *Scale) Process() {
	s.Result = s.Value * s.By
	s.Trigger("done")
}
)",
                                      "go");
  PhGraphNode node;
  PhScriptHost &host = PhScriptHost::ensure(node);
  host.setScriptAsset(script);
  host.setScriptClass("Scale");
  ASSERT_TRUE(node.reloadScript()) << host.scriptDiagnostic();
  ASSERT_TRUE(host.attachScript()) << host.scriptDiagnostic();

  ASSERT_EQ(node.portCount(), 6u);
  EXPECT_EQ(node.findInput("value")->dataType(), "number");
  EXPECT_EQ(node.findInput("any")->dataType(), "any");
  EXPECT_TRUE(node.findInput("go")->isExec());
  EXPECT_TRUE(node.findOutput("done")->isExec());

  const uint64_t before = node.findOutput("done")->revision();
  node.findInput("value")->setValue(2.5);
  node.process();
  EXPECT_DOUBLE_EQ(node.findOutput("result")->value().toDouble(), 5.0);
  EXPECT_GT(node.findOutput("done")->revision(), before);
}

// A build has only what its scripts name of the API; an editor reads it all.
TEST_F(PhantomGoEngineTest, TheWholeApiIsGo) {
  ASSERT_TRUE(load("none", "package scripts\n").success);
  PhProcess vet;
  ASSERT_TRUE(vet.start(PH_GO, {"vet", "phantom/engine"},
                        {{"CGO_ENABLED", "1"},
                         {"GOFLAGS", "-mod=readonly"},
                         {"GOPROXY", "off"},
                         {"GOWORK", "off"},
                         {"GOTOOLCHAIN", "local"}},
                        {"GOOS", "GOARCH"}, folder.string()));
  std::string said;
  for (std::string line; vet.readLine(line);)
    said += line + "\n";
  EXPECT_EQ(vet.wait(), 0) << said;
}

TEST_F(PhantomGoEngineTest, ANewScriptIsOfItsFoldersPackage) {
  const auto packageIn = [&](const char *name) {
    const std::string code = scripting->getSourceTemplate(
        "go", "New One", "Component3d", (folder / "assets" / name).string());
    return code.substr(0, code.find('\n'));
  };
  EXPECT_EQ(packageIn("Robot Arm"), "package robotarm");
  EXPECT_EQ(packageIn("動き"), "package scripts");
  EXPECT_EQ(packageIn("func"), "package scripts");
  fs::create_directories(folder / "assets" / "arm");
  std::ofstream(folder / "assets" / "arm" / "new.go") << "";
  std::ofstream(folder / "assets" / "arm" / "old.go")
      << "// Package kin is of the arm.\npackage kin\n";
  EXPECT_EQ(packageIn("arm"), "package kin");

  EXPECT_EQ(
      scripting->renameClassInCode(
          "go", "func NewArm() *Arm { return &Arm{} } // Arms", "Arm", "Leg"),
      "func NewLeg() *Leg { return &Leg{} } // Arms");
}
