// Control Panel: what a page is told, what it may set, who may, and what a
// graph hears of it. All of it over HTTP, as a browser has it.

#include <asset/PhAssetServer.hpp>
#include <core/PhBase64.hpp>
#include <core/PhColor.hpp>
#include <graph/nodes/variables/PhControlPanelNode.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhHttpClient.hpp>
#include <network/PhIpAddress.hpp>
#include <network/PhTcpListener.hpp>
#include <resource/control/PhControlPanelResource.hpp>
#include <resource/control/PhVariablesPresetResource.hpp>
#include <resource/control/PhVariablesResource.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>
#include <settings/PhCredentialSettings.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhGraphAssetsTest.hpp"

#include <atomic>
#include <map>
#include <mutex>
#include <optional>
#include <thread>

#include <nlohmann/json.hpp>

namespace {

using json = nlohmann::json;
using Kind = PhPanelControlKind;
using Members = std::map<std::string, PhVariant>;
using namespace std::chrono_literals;

uint16_t freeTcpPort() {
  PhTcpListener listener;
  listener.listen(PhEndpoint(PhIpAddress::loopback(), 0));
  return listener.localEndpoint().port();
}

template <class Done> bool soon(const Done &done) {
  for (int i = 0; i < 1000; ++i) {
    if (done())
      return true;
    std::this_thread::sleep_for(5ms);
  }
  return done();
}

// A browser with the page open: what it was told last.
class Viewer {
public:
  Viewer(uint16_t port, PhHttpClient::Headers headers = {})
      : _client("http://127.0.0.1:" + std::to_string(port)) {
    _client.setReadTimeout(30);
    _thread = std::jthread([this, headers = std::move(headers)] {
      _client.getStream(
          "/panel/events",
          [this](const char *data, size_t size) {
            std::lock_guard lock(_mutex);
            _text.append(data, size);
            for (size_t end; (end = _text.find("\n\n")) != std::string::npos;
                 _text.erase(0, end + 2))
              take(_text.substr(0, end));
            return !_closed;
          },
          headers);
      _over = true;
    });
  }
  ~Viewer() { close(); }
  void close() {
    _closed = true;
    _client.cancel();
    if (_thread.joinable())
      _thread.join();
  }
  json panel() const {
    std::lock_guard lock(_mutex);
    return _panel;
  }
  json value(int control) const {
    std::lock_guard lock(_mutex);
    return _values.value(std::to_string(control), json());
  }
  std::string refused() const {
    std::lock_guard lock(_mutex);
    return _refused;
  }
  bool isOver() const { return _over; }
  bool isThere() const {
    return soon([this] { return panel().is_object(); });
  }

private:
  void take(const std::string &event) {
    const size_t data = event.find("\ndata: ");
    if (data == std::string::npos)
      return;
    const json value = json::parse(event.substr(data + 7));
    if (event.starts_with("event: panel")) {
      _panel = value;
      _values = json::object();
    } else if (event.starts_with("event: values")) {
      _values.update(value);
    } else {
      _refused = value.get<std::string>();
    }
  }

  PhHttpClient _client;
  mutable std::mutex _mutex;
  std::string _text;
  json _panel;
  json _values = json::object();
  std::string _refused;
  std::atomic<bool> _closed{false};
  std::atomic<bool> _over{false};
  std::jthread _thread;
};

// A flow with two states, as the engine has those that play.
class TwoStates : public PhPanelFlows {
public:
  std::string options() override { return "show\tShow"; }
  std::optional<Now> now(const std::string &flow) override {
    std::lock_guard lock(mutex);
    return flow.empty() && plays ? std::optional(state) : std::nullopt;
  }
  bool ask(const std::string &, Ask what, const std::string &id) override {
    std::lock_guard lock(mutex);
    asked.emplace_back(what, id);
    return id != "gone";
  }
  std::mutex mutex;
  bool plays = true;
  Now state{.states = {{"a", "Attract"}, {"b", "<Main>"}}, .on = "a"};
  std::vector<std::pair<Ask, std::string>> asked;
};

class PhControlPanelTest : public PhGraphAssetsTest {
protected:
  void SetUp() override {
    PhGraphAssetsTest::SetUp();
    show->setVariables({"level (number 0..1) = 0.25: of everything",
                        "count (number) = 3", "fog (bool)",
                        "scene (text) = intro", "tint (color) = [1, 0.5, 0]",
                        "aim (vec2)", "place (vec3)"});
    panel->setPort(port);
    panel->setVariables(show);
  }
  void TearDown() override {
    if (scene.isRunning())
      scene.stop();
    while (panel->isEnabled())
      panel->disable();
    PhGraphAssetsTest::TearDown();
  }

  void serve() {
    panel->enable();
    ASSERT_TRUE(serves()) << panel->status().message;
  }
  bool serves() const {
    return soon([&] { return panel->status().message.starts_with("Serving"); });
  }
  PhHttpClient client() const {
    PhHttpClient made("http://127.0.0.1:" + std::to_string(port));
    made.setReadTimeout(20);
    return made;
  }
  // As the page sends it. No value is a press.
  PhHttpClient::Response send(const Viewer &viewer, int control,
                              std::optional<json> value = std::nullopt,
                              const PhHttpClient::Headers &headers = {}) const {
    json body = {{"control", control},
                 {"revision", viewer.panel()["revision"]}};
    if (value)
      body["value"] = *value;
    return client().post("/panel", body.dump(), "application/json", headers);
  }
  static PhPanelControl control(Kind kind, std::string variable) {
    PhPanelControl made;
    made.kind = kind;
    made.variable = std::move(variable);
    return made;
  }
  static PhPanelControl button(std::string name) {
    PhPanelControl made;
    made.kind = Kind::Button;
    made.name = std::move(name);
    return made;
  }

  uint16_t port = freeTcpPort();
  std::shared_ptr<PhVariablesResource> show =
      std::make_shared<PhVariablesResource>();
  std::shared_ptr<PhControlPanelResource> panel =
      std::make_shared<PhControlPanelResource>();
  PhGraphScene scene;
};

} // namespace

TEST_F(PhControlPanelTest, HasAControlForEachVariableWhenNoneAreListed) {
  panel->setTitle("<Evening>");
  serve();
  const auto page = client().get("/panel");
  ASSERT_EQ(page.status, 200);
  EXPECT_NE(page.body.find("&lt;Evening&gt;"), std::string::npos);
  EXPECT_EQ(page.body.find("<Evening>"), std::string::npos);

  const Viewer viewer(port);
  ASSERT_TRUE(viewer.isThere());
  const json shown = viewer.panel();
  EXPECT_EQ(shown["title"], "<Evening>");
  std::vector<std::string> kinds;
  for (const json &each : shown["controls"])
    kinds.push_back(each["kind"]);
  EXPECT_EQ(kinds,
            (std::vector<std::string>{"slider", "field", "toggle", "field",
                                      "color", "pad", "display"}));
  EXPECT_EQ(shown["controls"][0]["name"], "level");
  EXPECT_EQ(shown["controls"][0]["max"], 1.0);
  EXPECT_EQ(shown["controls"][0]["description"], "of everything");
  ASSERT_TRUE(soon([&] { return !viewer.value(6).is_null(); }));
  EXPECT_EQ(viewer.value(0), 0.25);
  EXPECT_EQ(viewer.value(2), false);
  EXPECT_EQ(viewer.value(3), "intro");
  EXPECT_EQ(viewer.value(4), json({1.0, 0.5, 0.0, 1.0}));
  EXPECT_EQ(viewer.value(5), json({0.0, 0.0}));
}

TEST_F(PhControlPanelTest, SetsWhatIsMovedAndFollowsWhatIsSetElsewhere) {
  serve();
  const Viewer viewer(port);
  const Viewer other(port);
  ASSERT_TRUE(viewer.isThere() && other.isThere());
  EXPECT_TRUE(soon([&] { return panel->viewers() == 2; }));
  EXPECT_EQ(send(viewer, 0, 0.75).status, 200);
  EXPECT_DOUBLE_EQ(show->value("level").toReal(), 0.75);
  EXPECT_TRUE(soon([&] { return other.value(0) == 0.75; }));
  EXPECT_EQ(send(viewer, 0, 7.0).status, 200);
  EXPECT_DOUBLE_EQ(show->value("level").toReal(), 1.0) << "in its range";
  EXPECT_EQ(send(viewer, 1, 40).status, 200);
  EXPECT_DOUBLE_EQ(show->value("count").toReal(), 40.0);
  EXPECT_EQ(send(viewer, 2, true).status, 200);
  EXPECT_TRUE(show->value("fog").toBool());
  EXPECT_EQ(send(viewer, 3, "main").status, 200);
  EXPECT_EQ(show->value("scene").toString(), "main");
  EXPECT_EQ(send(viewer, 4, json({0.0, 0.0, 1.0, 0.5})).status, 200);
  const auto tint = show->value("tint").getAs<PhColor>();
  ASSERT_TRUE(tint);
  EXPECT_FLOAT_EQ(tint->b, 1.0f);
  EXPECT_FLOAT_EQ(tint->a, 0.5f);
  EXPECT_EQ(send(viewer, 5, json({0.5, -4.0})).status, 200);
  EXPECT_TRUE(soon([&] { return viewer.value(5) == json({0.5, 0.0}); }));

  // A fade is seen on its way, and to its end.
  show->setValue("level", PhVariant(0.0));
  show->fadeTo("level", PhVariant(1.0), 0.4, PhTweenEasing::Linear);
  EXPECT_TRUE(soon([&] {
    const json now = viewer.value(0);
    return now.is_number() && now > 0.05 && now < 0.95;
  }));
  EXPECT_TRUE(soon([&] { return viewer.value(0) == 1.0; }));
}

TEST_F(PhControlPanelTest, TakesNothingAControlCouldNotSay) {
  auto choice = control(Kind::Choice, "scene");
  choice.choices = "intro\n\n main \nend";
  auto number = control(Kind::Choice, "count");
  number.choices = "1\n2";
  panel->setControls({choice, control(Kind::Display, "level"),
                      control(Kind::Slider, "count"), number,
                      control(Kind::Pad, "fog"), control(Kind::Auto, "gone")});
  serve();
  const Viewer viewer(port);
  ASSERT_TRUE(viewer.isThere());
  const json controls = viewer.panel()["controls"];
  ASSERT_EQ(controls.size(), 5u) << "one of no variable is not there";
  EXPECT_EQ(controls[0]["choices"], json({"intro", "main", "end"}));
  EXPECT_EQ(controls[4]["kind"], "toggle") << "what suits it";

  EXPECT_EQ(send(viewer, 0, "main").status, 200);
  EXPECT_EQ(show->value("scene").toString(), "main");
  EXPECT_EQ(send(viewer, 0, "elsewhere").status, 400);
  EXPECT_EQ(show->value("scene").toString(), "main");
  EXPECT_EQ(send(viewer, 1, 1.0).status, 400) << "it only shows it";
  EXPECT_DOUBLE_EQ(show->value("level").toReal(), 0.25);
  EXPECT_EQ(send(viewer, 2, 9.0).status, 200);
  EXPECT_DOUBLE_EQ(show->value("count").toReal(), 1.0) << "to its own end";
  EXPECT_EQ(send(viewer, 3, "2").status, 200);
  EXPECT_DOUBLE_EQ(show->value("count").toReal(), 2.0);
  for (const json &wrong : {json("on"), json(1), json(), json({true})})
    EXPECT_EQ(send(viewer, 4, wrong).status, 400) << wrong.dump();
  EXPECT_FALSE(show->value("fog").toBool());
  EXPECT_EQ(send(viewer, 5, 1.0).status, 400);
  EXPECT_EQ(send(viewer, 4).status, 400) << "it is no button";
  EXPECT_EQ(client().post("/panel", "{").status, 400);
  EXPECT_EQ(client().post("/panel", R"({"control":-1})").status, 400);

  // What the page shows is not what there is any more.
  const std::string former = viewer.panel()["revision"];
  panel->setControls({control(Kind::Toggle, "fog")});
  EXPECT_EQ(
      client()
          .post("/panel",
                json({{"control", 0}, {"value", true}, {"revision", former}})
                    .dump())
          .status,
      409);
  EXPECT_FALSE(show->value("fog").toBool());
  ASSERT_TRUE(soon([&] { return viewer.panel()["controls"].size() == 1; }));
  EXPECT_EQ(send(viewer, 0, true).status, 200);
  EXPECT_TRUE(show->value("fog").toBool());
}

TEST_F(PhControlPanelTest, TheStatesOfAFlowAreGoneTo) {
  using Ask = PhPanelFlows::Ask;
  TwoStates flows;
  PhControlPanelResource::setFlows(&flows);
  panel->setControls({control(Kind::Flow, "")});
  EXPECT_EQ(panel->controls().front().flowOptions(), "show\tShow");
  EXPECT_FALSE(panel->controls().front().hasVariable());
  serve();
  {
    const Viewer viewer(port);
    ASSERT_TRUE(viewer.isThere());
    const json shown = viewer.panel()["controls"][0];
    EXPECT_EQ(shown["kind"], "flow");
    ASSERT_EQ(shown["states"].size(), 2u);
    EXPECT_EQ(shown["states"][1]["name"], "<Main>");
    ASSERT_TRUE(soon([&] { return viewer.value(0).is_object(); }));
    EXPECT_EQ(viewer.value(0)["on"], "a");

    EXPECT_EQ(send(viewer, 0, json{{"go", "b"}}).status, 200);
    EXPECT_EQ(send(viewer, 0, json{{"prepare", "a"}}).status, 200);
    EXPECT_EQ(send(viewer, 0, json{{"take", true}}).status, 200);
    EXPECT_EQ(send(viewer, 0, json{{"letGo", true}}).status, 200);
    const std::vector<std::pair<Ask, std::string>> wanted{{Ask::GoTo, "b"},
                                                          {Ask::Prepare, "a"},
                                                          {Ask::Take, ""},
                                                          {Ask::LetGo, ""}};
    EXPECT_EQ(flows.asked, wanted);
    EXPECT_EQ(send(viewer, 0, json{{"go", "gone"}}).status, 400);
    for (const json &wrong :
         {json("b"), json(), json{{"go", 1}}, json{{"go", ""}},
          json{{"take", false}}, json{{"stop", true}},
          json{{"go", "a"}, {"take", true}}})
      EXPECT_EQ(send(viewer, 0, wrong).status, 400) << wrong.dump();
    EXPECT_EQ(flows.asked.size(), 5u) << "nothing of that was asked for";

    // It goes on of its own accord.
    {
      std::lock_guard lock(flows.mutex);
      flows.state.on = "b";
      flows.state.isLed = true;
    }
    EXPECT_TRUE(soon([&] { return viewer.value(0)["on"] == "b"; }));
    EXPECT_EQ(send(viewer, 0, json{{"go", "a"}}).status, 400) << "it is led";
    {
      std::lock_guard lock(flows.mutex);
      flows.plays = false;
    }
    EXPECT_TRUE(soon([&] {
      const json value = viewer.value(0);
      return value.is_object() && value["playing"] == false;
    }));
    EXPECT_EQ(send(viewer, 0, json{{"go", "a"}}).status, 400);
  }
  while (panel->isEnabled())
    panel->disable();
  PhControlPanelResource::setFlows(nullptr);
}

TEST_F(PhControlPanelTest, AButtonGoesToItsPresetAndIsHeardByAGraph) {
  auto bright = std::make_shared<PhVariablesPresetResource>();
  bright->setVariables(show);
  bright->setValues(
      PhVariant(std::make_shared<Members>(Members{{"level", PhVariant(1.0)}})));
  auto lit = button("Lit");
  lit.preset = bright;
  auto broken = button("Broken");
  broken.preset = std::make_shared<PhVariablesPresetResource>();
  panel->setControls({lit, button("Bang"), broken});
  EXPECT_EQ(panel->buttonOptions(), "Lit\nBang\nBroken");

  auto *any = add<PhControlPanelNode>(scene);
  any->setPanel(panel);
  auto *bang = add<PhControlPanelNode>(scene);
  bang->setPanel(panel);
  bang->setButton("Bang");
  EXPECT_EQ(bang->buttonOptions(), "Lit\nBang\nBroken");
  auto *anyCount = add<PhPulseCountNode>(scene);
  auto *bangCount = add<PhPulseCountNode>(scene);
  wire(scene, any, "pressed", anyCount, "in");
  wire(scene, bang, "pressed", bangCount, "in");
  const auto count = [](PhGraphNode *node) {
    const PhVariant &value = node->findOutput("count")->value();
    return value.isValid() ? static_cast<int>(value.toReal()) : 0;
  };
  const auto steps = [&](const std::function<bool()> &done) {
    return soon([&] {
      scene.update(1.0 / 60.0);
      return done();
    });
  };
  // Playing the graph is what serves it.
  scene.load();
  EXPECT_FALSE(panel->isEnabled()) << "an open scene that stands still";
  scene.start();
  ASSERT_TRUE(serves()) << panel->status().message;
  const Viewer viewer(port);
  ASSERT_TRUE(viewer.isThere());

  EXPECT_EQ(send(viewer, 0).status, 200);
  EXPECT_DOUBLE_EQ(show->value("level").toReal(), 1.0);
  EXPECT_TRUE(steps([&] { return count(anyCount) == 1; }));
  EXPECT_EQ(any->findOutput("name")->value().toString(), "Lit");
  EXPECT_EQ(count(bangCount), 0);
  // Two before the graph looks are two.
  EXPECT_EQ(send(viewer, 1).status, 200);
  EXPECT_EQ(send(viewer, 1).status, 200);
  EXPECT_TRUE(
      steps([&] { return count(anyCount) == 3 && count(bangCount) == 2; }));
  EXPECT_EQ(send(viewer, 2).status, 400) << "its preset is of no variables";
  EXPECT_TRUE(steps(
      [&] { return any->findOutput("viewers")->value().toReal() == 1.0; }));

  // The editor stops a scene without unloading it.
  scene.stop();
  EXPECT_FALSE(panel->isEnabled());
  EXPECT_TRUE(soon([&] { return viewer.isOver(); })) << "the page is let go of";
}

TEST_F(PhControlPanelTest, IsOnlyForThoseWhoMay) {
  // Nothing beyond this machine without a password.
  panel->setAddress("0.0.0.0");
  panel->enable();
  EXPECT_TRUE(soon([&] {
    return panel->status().message.find("no password") != std::string::npos;
  })) << panel->status().message;
  EXPECT_EQ(client().get("/panel").status, 0);

  // With none, no name but this machine's: another site's may lead here.
  panel->setAddress("127.0.0.1");
  ASSERT_TRUE(serves()) << panel->status().message;
  {
    const Viewer viewer(port);
    ASSERT_TRUE(viewer.isThere());
    const std::string here = "127.0.0.1:" + std::to_string(port);
    EXPECT_EQ(send(viewer, 0, 0.5, {{"Origin", "http://" + here}}).status, 200);
    EXPECT_EQ(send(viewer, 0, 0.9, {{"Origin", "http://evil.example"}}).status,
              403);
    EXPECT_EQ(client().get("/panel", {{"Host", "evil.example"}}).status, 403);
    const Viewer rebound(port, {{"Host", "evil.example"}});
    EXPECT_TRUE(soon([&] { return !rebound.refused().empty(); }));
    EXPECT_TRUE(rebound.panel().is_null());
    // As a form on another site could send it, without being asked.
    EXPECT_EQ(client()
                  .post("/panel",
                        json({{"control", 0},
                              {"value", 0.9},
                              {"revision", viewer.panel()["revision"]}})
                            .dump(),
                        "text/plain")
                  .status,
              415);
    EXPECT_DOUBLE_EQ(show->value("level").toReal(), 0.5);
  }

  PhSettingsServer::section<PhCredentialSettings>()->secrets["panel"] =
      "open sesame";
  panel->setUser("ann");
  panel->setCredential("panel");
  ASSERT_TRUE(soon([&] { return client().get("/panel").status == 401; }));
  const auto as = [](const std::string &who) {
    return PhHttpClient::Headers{
        {"Authorization", "Basic " + phBase64Encode(who)}};
  };
  EXPECT_EQ(client().get("/panel", as("ann:guess")).status, 401);
  EXPECT_EQ(client().get("/panel", as("bob:open sesame")).status, 401);
  EXPECT_EQ(client().get("/panel", as("ann:open sesame")).status, 200);
  const Viewer stranger(port);
  EXPECT_TRUE(soon([&] { return !stranger.refused().empty(); }));
  EXPECT_TRUE(stranger.panel().is_null());
  const Viewer ann(port, as("ann:open sesame"));
  ASSERT_TRUE(ann.isThere());
  EXPECT_EQ(send(ann, 0, 0.1).status, 401);
  EXPECT_EQ(send(ann, 0, 0.1, as("ann:open sesame")).status, 200);
  EXPECT_DOUBLE_EQ(show->value("level").toReal(), 0.1);
  PhSettingsServer::section<PhCredentialSettings>()->secrets.erase("panel");
}

TEST_F(PhControlPanelTest, ThePortIsNotUsedUpByThosePagesThatAreOpen) {
  serve();
  std::vector<std::unique_ptr<Viewer>> viewers;
  for (int i = 0; i < 12; ++i) {
    viewers.push_back(std::make_unique<Viewer>(port));
    ASSERT_TRUE(viewers.back()->isThere()) << i;
  }
  const Viewer late(port);
  EXPECT_TRUE(soon([&] { return !late.refused().empty(); }));
  EXPECT_EQ(send(*viewers.front(), 0, 0.5).status, 200) << "all still answered";
  viewers.pop_back();
  EXPECT_TRUE(soon([&] { return panel->viewers() < 12; }));
  const Viewer next(port);
  EXPECT_TRUE(next.isThere());
}

TEST_F(PhControlPanelTest, IsFilledWithWhatItHasNoControlForAndReadBack) {
  auto &assets = PhEngine::instance().getSubsystem<PhAssetServer>();
  ASSERT_TRUE(assets.createAsset("VariablesResource", "assets://Show.asset"));
  const auto saved = std::dynamic_pointer_cast<PhVariablesResource>(
      assets.openAsset("assets://Show.asset"));
  ASSERT_TRUE(saved);
  saved->setVariables({"a (number)", "b (number)"});
  panel->setVariables(saved);
  auto pad = control(Kind::Field, "b");
  pad.name = "Second";
  pad.page = "More";
  panel->setControls({pad, button("Go")});
  panel->fill();
  const auto controls = panel->controls();
  ASSERT_EQ(controls.size(), 3u);
  EXPECT_EQ(controls[2].variable, "a");
  EXPECT_EQ(controls[2].variableOptions(), saved->variableOptions());
  panel->fill();
  EXPECT_EQ(panel->controls().size(), 3u) << "there is one for each now";

  const PhArchiveRefResolver refs = PhAssetServer::referenceResolver();
  const PhArchive file =
      PhReflectionArchive::save(panel.get(), panel->typeInfo(), &refs);
  PhControlPanelResource read;
  PhReflectionArchive::load(&read, read.typeInfo(), file, &refs);
  EXPECT_EQ(read.controls(), panel->controls());
  EXPECT_EQ(read.variables().get(), saved.get());
  EXPECT_EQ(read.port(), port);
}
