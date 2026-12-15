#include <PhEngine.hpp>
#include <asset/PhAssetServer.hpp>
#include <audio/PhAudioBuffer.hpp>
#include <command/PhCommandServer.hpp>
#include <command/graph/PhCreateGraphNodeCommand.hpp>
#include <command/graph/PhGroupNodesCommand.hpp>
#include <command/graph/PhRemoveGraphNodeCommand.hpp>
#include <command/graph/PhUngroupNodesCommand.hpp>
#include <command/graph/PhUnpackGraphCommand.hpp>
#include <core/PhObjectRegistry.hpp>
#include <network/PhHttpServer.hpp>
#include <os/PhFilePath.hpp>
#include <scene/PhDropServer.hpp>
#include <scene/graph/PhGraphConnection.hpp>
#include <scene/graph/PhGraphInterfaceNode.hpp>
#include <scene/graph/PhGraphNode.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include <scene/graph/PhGraphScene.hpp>
#include <scene/graph/PhGraphValue.hpp>
#include <scene/graph/PhGroupNode.hpp>
#include <scene/graph/PhSignalChainBuilder.hpp>
#include <scene/graph/PhTextTemplate.hpp>
#include <scene/graph/nodes/audio/PhAudioGainNode.hpp>
#include <scene/graph/nodes/flow/PhFlipFlopNode.hpp>
#include <scene/graph/nodes/flow/PhManualTriggerNode.hpp>
#include <scene/graph/nodes/graph/PhGraphInputNode.hpp>
#include <scene/graph/nodes/graph/PhGraphOutputNode.hpp>
#include <scene/graph/nodes/graph/PhGraphReferenceNode.hpp>
#include <scene/graph/nodes/math/PhMathNode.hpp>
#include <scene/graph/nodes/network/PhHttpRequestNode.hpp>
#include <scene/graph/nodes/signal/PhSignalMixInputNode.hpp>
#include <scene/graph/nodes/signal/PhSignalOperatorNodes.hpp>
#include <scene/graph/nodes/signal/PhSignalOutputNode.hpp>
#include <scene/graph/nodes/text/PhFormatTextNode.hpp>
#include <scene/graph/nodes/text/PhJsonGetNode.hpp>
#include <scene/graph/nodes/time/PhTickNode.hpp>
#include <scene/graph/run/PhGraphRunServer.hpp>
#include <scene/graph/run/PhGraphRunner.hpp>

#include <atomic>
#include <chrono>
#include <filesystem>
#include <functional>
#include <map>
#include <memory>
#include <string>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;
using namespace std::chrono_literals;

PhVariant json(const std::string &text) {
  return phValueFromJson(text).value_or(PhVariant());
}

PhVariant text(const char *value) { return PhVariant(std::string(value)); }

template <typename T> T *add(PhGraphScene &scene) {
  return static_cast<T *>(scene.addNode(std::make_shared<T>()));
}

void wire(PhGraphScene &scene, PhGraphNode *from, const char *output,
          PhGraphNode *to, const char *input) {
  ASSERT_NE(scene.connectByPortNames(from, output, to, input), nullptr)
      << from->getName() << "." << output << " -> " << to->getName() << "."
      << input;
}

std::shared_ptr<PhGraphDefinition> definitionOf(const PhGraphScene &scene) {
  return std::make_shared<PhGraphDefinition>(
      phReadGraph(scene.saveArchive(), "Test"));
}

PhGraphRunInfo runOnce(const PhGraphScene &scene, const PhVariant &input,
                       std::stop_token stop = {}) {
  PhGraphRunRequest request;
  request.definition = definitionOf(scene);
  request.input = input;
  request.stop = std::move(stop);
  return phRunGraph(request);
}

} // namespace

// ---------------------------------------------------------------- Values

TEST(PhGraphValue, APathLeadsToOneValue) {
  const PhVariant rows =
      json(R"({"rows":[{"zone":"north","n":3,"x":0.5,"ok":true,"gone":null,)"
           R"("tags":["a","b"]}]})");
  EXPECT_EQ(phValueAt(rows, "rows[0].zone")->toString(), "north");
  EXPECT_EQ(phValueAt(rows, "$.rows.0.n")->toInteger(), 3);
  EXPECT_EQ(phValueAt(rows, "rows[0].x")->toReal(), 0.5);
  EXPECT_TRUE(phValueAt(rows, "rows[0].ok")->toBool());
  ASSERT_TRUE(phValueAt(rows, "rows[0].gone"));
  EXPECT_TRUE(!phValueAt(rows, "rows[0].gone")->isValid() ||
              phValueAt(rows, "rows[0].gone")->isNull());
  EXPECT_EQ(phValueText(*phValueAt(rows, "rows[0].tags")), R"(["a","b"])");
  EXPECT_EQ(phValueAt(rows, "rows[0].tags[1]")->toString(), "b");
  EXPECT_FALSE(phValueAt(rows, "rows[1]"));
  EXPECT_FALSE(phValueAt(rows, "rows[0].nope"));
  EXPECT_FALSE(phValueAt(rows, "rows[x]"));
  EXPECT_FALSE(phValueAt(rows, "rows[0"));
  // Text is read as JSON when there is somewhere to go in it.
  EXPECT_EQ(phValueAt(text(R"({"a":{"b":7}})"), "a.b")->toInteger(), 7);
  EXPECT_FALSE(phValueAt(text("not json"), "a"));
}

TEST(PhGraphValue, AValueReadsAsAPersonWritesIt) {
  EXPECT_EQ(phValueText(PhVariant()), "");
  EXPECT_EQ(phValueText(PhVariant(3.0)), "3");
  EXPECT_EQ(phValueText(PhVariant(2.5)), "2.5");
  EXPECT_EQ(phValueText(PhVariant(true)), "true");
  EXPECT_EQ(phValueText(text("日本語")), "日本語");
  EXPECT_EQ(phValueJson(PhVariant()), "null");
  EXPECT_EQ(phValueJson(text("a \"b\"")), R"("a \"b\"")");
  EXPECT_EQ(phValueJson(json(R"([1,{"a":null}])")), R"([1,{"a":null}])");
}

// ------------------------------------------------------------- Templates

TEST(PhTextTemplate, OnlyNamesInDoubleBracesAreHoles) {
  EXPECT_EQ(
      PhTextTemplate::names("{{a}} {{ order.items[0].name }} {{a.b}} {{名前}}"),
      (std::vector<std::string>{"a", "order", "名前"}));
  // JSON's, CSS's and a prompt's own braces.
  for (const char *plain : {R"({"a": {"b": {}}})", "p { color: red }", "{{}}",
                            "{{ }}", "{a}", "{{a b}}", "{{a", "{{\"a\": 1}}"})
    EXPECT_TRUE(PhTextTemplate::names(plain).empty()) << plain;
}

TEST(PhTextTemplate, AValueIsWrittenForWhereItGoes) {
  const std::map<std::string, PhVariant> values = {
      {"name", text("A&B \"c\"")},
      {"base", text("http://host/x")},
      {"order", json(R"({"n": 2, "tags": ["x"]})")}};
  const auto get = [&](const std::string &name) {
    const auto it = values.find(name);
    return it == values.end() ? PhVariant() : it->second;
  };
  const auto fill = [&](const char *t, PhTextEncoding encoding) {
    return PhTextTemplate::fill(t, get, encoding);
  };
  EXPECT_EQ(fill("{{name}} {{order.n}} {{order.tags}}", PhTextEncoding::None),
            R"(A&B "c" 2 ["x"])");
  EXPECT_EQ(fill("{{base}}/q?n={{name}}", PhTextEncoding::Url),
            "http://host/x/q?n=A%26B%20%22c%22");
  EXPECT_EQ(fill(R"({"a": {{name}}, "b": "for {{name}}", "c": {{order.tags}}})",
                 PhTextEncoding::Json),
            R"({"a": "A&B \"c\"", "b": "for A&B \"c\"", "c": ["x"]})");
  EXPECT_EQ(fill("<b>{{name}}</b>", PhTextEncoding::Html),
            "<b>A&amp;B &quot;c&quot;</b>");
  std::vector<std::string> missing;
  EXPECT_EQ(PhTextTemplate::fill("[{{order.x}}]", get, PhTextEncoding::None,
                                 &missing),
            "[]");
  EXPECT_EQ(missing, (std::vector<std::string>{"order.x"}));
}

TEST(PhTextTemplate, AHoleIsAPinThatKeepsItsWire) {
  PhGraphScene scene;
  auto *source = add<PhFormatTextNode>(scene);
  auto *node = add<PhFormatTextNode>(scene);
  node->setFormat("{{a}} and {{b}}");
  ASSERT_NE(node->findInput("a"), nullptr);
  ASSERT_NE(node->findInput("b"), nullptr);
  wire(scene, source, "text", node, "a");
  const PhGraphPort *pin = node->findInput("a");

  node->setFormat("{{c}} and {{a.x}}");
  EXPECT_EQ(node->findInput("a"), pin);
  EXPECT_EQ(node->findInput("b"), nullptr);
  ASSERT_NE(node->findInput("c"), nullptr);

  // Undone: the name is back, and so is what it was wired to.
  node->setFormat("nothing");
  EXPECT_EQ(node->findInput("a"), nullptr);
  node->setFormat("{{a}}");
  EXPECT_EQ(node->findInput("a"), pin);
  EXPECT_EQ(node->wiredInto("a"), source);

  // And it comes back from the file.
  PhGraphScene loaded;
  ASSERT_TRUE(loaded.loadArchiveText(scene.dumpArchive()));
  auto *again = loaded.findNode(node->getId());
  ASSERT_NE(again, nullptr);
  EXPECT_EQ(again->getInputs().size(), 1u);
  ASSERT_NE(again->wiredInto("a"), nullptr);
  EXPECT_EQ(again->wiredInto("a")->getId(), source->getId());
}

TEST(PhGraphParameter, ALineDeclaresAPin) {
  const auto parse = [](const char *line) {
    return PhGraphParameter::parse(line).value_or(PhGraphParameter());
  };
  EXPECT_EQ(parse("zone").name, "zone");
  EXPECT_EQ(parse("zone").type, "any");
  EXPECT_FALSE(parse("zone").fallback.isValid());
  EXPECT_FALSE(PhGraphParameter::parse("  : nothing"));

  const PhGraphParameter speed =
      parse("speed (number) = 0.5: how fast, in m/s: slowly");
  EXPECT_EQ(speed.name, "speed");
  EXPECT_EQ(speed.type, "number");
  EXPECT_EQ(speed.fallback.toReal(), 0.5);
  EXPECT_EQ(speed.description, "how fast, in m/s: slowly");

  EXPECT_EQ(parse("url (text) = http://host:80/x: where").fallback.toString(),
            "http://host:80/x");
  EXPECT_EQ(parse("url (text) = http://host:80/x: where").description, "where");
  EXPECT_EQ(parse(R"(note (text) = "a: b": why)").fallback.toString(), "a: b");
  EXPECT_EQ(parse(R"(note (text) = "a: b": why)").description, "why");
  EXPECT_EQ(phValueJson(parse(R"(at (list) = [1, {"a": ":"}]: p)").fallback),
            R"([1,{"a":":"}])");
  EXPECT_TRUE(parse("on (bool) = true").fallback.toBool());
  EXPECT_TRUE(parse("go (pulse)").isExec());
  EXPECT_EQ(parse("camera (asset): which").type, "asset");
}

// ------------------------------------------------------------------ Runs

namespace {

class PhGraphRunTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    if (!PhEngine::getInstance().initialize())
      FAIL() << "Failed to initialize PhEngine";
  }
  static void TearDownTestSuite() { PhEngine::getInstance().finalize(); }

  void SetUp() override {
    oldAssetsRoot = PhFilePath::assetsRoot();
    root = fs::temp_directory_path() /
           (std::string("PhGraphRunTest_") +
            ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(root);
    fs::create_directories(root / "assets");
    PhFilePath::setAssetsRoot(root / "assets");
  }
  void TearDown() override {
    workflows().clear();
    PhFilePath::setAssetsRoot(oldAssetsRoot);
    fs::remove_all(root);
  }

  static PhGraphRunServer &workflows() {
    return PhEngine::getInstance().getSubsystem<PhGraphRunServer>();
  }

  // Saves the graph as an asset and returns its path.
  std::string save(const std::string &name, const PhGraphScene &scene) {
    auto &assets = PhEngine::getInstance().getSubsystem<PhAssetServer>();
    const std::string path = "assets://" + name + ".asset";
    if (!assets.getByPath(path)) {
      EXPECT_TRUE(assets.createAsset("GraphScene", path));
    }
    EXPECT_TRUE(scene.saveToFile(
        PhAssetServer::resolveSource(assets.assetByPath(path))));
    return path;
  }

  // Steps the engine until `done`, as its loop would.
  static bool eventually(const std::function<bool()> &done,
                         std::chrono::seconds most = 20s) {
    const auto end = std::chrono::steady_clock::now() + most;
    while (!done()) {
      if (std::chrono::steady_clock::now() > end)
        return false;
      PhEngine::getInstance().update();
      std::this_thread::sleep_for(1ms);
    }
    return true;
  }

  static PhGraphRunInfo finish(const std::string &id) {
    EXPECT_TRUE(eventually([&] { return workflows().getRun(id).isOver(); }));
    return workflows().getRun(id);
  }

  fs::path root;
  fs::path oldAssetsRoot;
};

// Input(name) -> "Hello {{name}}" -> Output(result)
void makeGreeting(PhGraphScene &scene, const char *format = "Hello {{name}}") {
  scene.setExecution(PhGraphExecution::PerEvent);
  auto *input = add<PhGraphInputNode>(scene);
  input->setInputs({"name (text): who to greet"});
  auto *format_ = add<PhFormatTextNode>(scene);
  format_->setFormat(format);
  auto *output = add<PhGraphOutputNode>(scene);
  wire(scene, input, "name", format_, "name");
  wire(scene, format_, "text", output, "result");
  wire(scene, input, "started", output, "finish");
}

std::string resultOf(const PhGraphRunInfo &run, const char *name = "result") {
  return phValueText(phValueAt(run.output, name).value_or(PhVariant()));
}

} // namespace

TEST_F(PhGraphRunTest, ACallRunsTheGraphToItsOutput) {
  PhGraphScene scene;
  makeGreeting(scene);
  const PhGraphRunInfo run = runOnce(scene, json(R"({"name": "Ada"})"));
  EXPECT_EQ(run.state, PhGraphRunState::Succeeded) << run.error;
  EXPECT_EQ(resultOf(run), "Hello Ada");
  // The graph it was made from is untouched, and still the one its ids find.
  for (const auto *node : scene.getNodes())
    EXPECT_EQ(PhObjectRegistry::resolve(node->getId()), node);
}

TEST_F(PhGraphRunTest, AnOpenGraphListensAndRunsNothingItself) {
  PhGraphScene scene;
  makeGreeting(scene);
  scene.load();
  scene.start();
  for (const auto *node : scene.getNodes())
    EXPECT_EQ(node->isStarted(), node->startsRun()) << node->getName();

  auto *input = dynamic_cast<PhGraphInputNode *>(scene.getNodes().front());
  ASSERT_NE(input, nullptr);
  input->setSample(R"({"name": "a sample"})");
  scene.processNode(input);
  const auto runs = workflows().getRuns();
  ASSERT_EQ(runs.size(), 1u);
  EXPECT_EQ(resultOf(finish(runs[0].id)), "Hello a sample");
  scene.stop();
}

TEST_F(PhGraphRunTest, ItSaysHowItEnded) {
  // A branch that leads nowhere is not a success.
  {
    PhGraphScene scene;
    scene.setExecution(PhGraphExecution::PerEvent);
    add<PhGraphInputNode>(scene);
    add<PhGraphOutputNode>(scene);
    EXPECT_EQ(runOnce(scene, {}).state, PhGraphRunState::NoOutput);
  }
  // A failure nothing takes up ends the run and names the node.
  PhGraphScene scene;
  scene.setExecution(PhGraphExecution::PerEvent);
  auto *input = add<PhGraphInputNode>(scene);
  auto *request = add<PhHttpRequestNode>(scene);
  request->setUrl("http://127.0.0.1:1/");
  auto *output = add<PhGraphOutputNode>(scene);
  wire(scene, input, "started", request, "trigger");
  wire(scene, request, "done", output, "finish");
  PhGraphRunInfo run = runOnce(scene, {});
  EXPECT_EQ(run.state, PhGraphRunState::Failed);
  EXPECT_EQ(run.nodeId, request->getId());
  EXPECT_EQ(run.nodeName, "HTTP Request");
  EXPECT_FALSE(run.error.empty());

  // Taken up, it is a branch like any other.
  wire(scene, request, "failed", output, "finish");
  wire(scene, request, "status", output, "result");
  run = runOnce(scene, {});
  EXPECT_EQ(run.state, PhGraphRunState::Succeeded) << run.error;
  EXPECT_EQ(resultOf(run), "0");

  // A continuous graph is not a workflow, nor is one with a node that never
  // ends.
  scene.setExecution(PhGraphExecution::Continuous);
  EXPECT_EQ(runOnce(scene, {}).state, PhGraphRunState::Failed);
  scene.setExecution(PhGraphExecution::PerEvent);
  add<PhTickNode>(scene);
  run = runOnce(scene, {});
  EXPECT_EQ(run.state, PhGraphRunState::Failed);
  EXPECT_NE(run.error.find("Tick"), std::string::npos) << run.error;
}

// Between two nodes a pulse runs there may be one that works out a value: it
// has to run in between, or the second reads what was there before.
TEST_F(PhGraphRunTest, ANodeReadsWhatTheOneBeforeItJustWrote) {
  PhGraphScene scene;
  scene.setExecution(PhGraphExecution::PerEvent);
  auto *input = add<PhGraphInputNode>(scene);
  input->setInputs({"order"});
  auto *get = add<PhJsonGetNode>(scene);
  get->setPath("items[1]");
  auto *format = add<PhFormatTextNode>(scene);
  format->setFormat("<{{item}} of {{order.items}}>");
  auto *output = add<PhGraphOutputNode>(scene);
  wire(scene, input, "order", get, "json");
  wire(scene, input, "order", format, "order");
  wire(scene, get, "value", format, "item");
  wire(scene, format, "text", output, "result");
  wire(scene, input, "started", output, "finish");
  EXPECT_EQ(resultOf(runOnce(scene, json(R"({"order":{"items":["a","b"]}})"))),
            R"(<b of ["a","b"]>)");
}

TEST_F(PhGraphRunTest, AHundredCallsAtOnceKeepTheirValuesApart) {
  std::atomic<int> now{0};
  std::atomic<int> most{0};
  PhHttpServer server;
  server.post("/echo", [&](const PhHttpServer::Request &request,
                           PhHttpServer::Reply &reply) {
    const int here = ++now;
    int seen = most;
    while (here > seen && !most.compare_exchange_weak(seen, here))
      ;
    std::this_thread::sleep_for(20ms);
    --now;
    reply.set(200, request.body, "application/json");
  });
  ASSERT_TRUE(server.start(PhEndpoint(PhIpAddress::loopback(), 0)));

  PhGraphScene scene;
  scene.setExecution(PhGraphExecution::PerEvent);
  auto *input = add<PhGraphInputNode>(scene);
  input->setInputs({"n (number)"});
  auto *request = add<PhHttpRequestNode>(scene);
  request->setUrl("http://127.0.0.1:" + std::to_string(server.port()) +
                  "/echo");
  request->setMethod(PhHttpRequestNode::Method::Post);
  request->setBody(R"({"got": {"n": {{n}}}})");
  auto *get = add<PhJsonGetNode>(scene);
  get->setPath("got.n");
  auto *output = add<PhGraphOutputNode>(scene);
  output->setOutputs({"n", "asked"});
  wire(scene, input, "n", request, "n");
  wire(scene, input, "started", request, "trigger");
  wire(scene, request, "json", get, "json");
  wire(scene, get, "value", output, "n");
  wire(scene, input, "n", output, "asked");
  wire(scene, request, "done", output, "finish");
  const std::string path = save("Echo", scene);

  std::vector<std::string> ids;
  for (int i = 0; i < 100; ++i)
    ids.push_back(
        workflows().start(path, json(R"({"n": )" + std::to_string(i) + "}")));
  for (int i = 0; i < 100; ++i) {
    const PhGraphRunInfo run = finish(ids[static_cast<size_t>(i)]);
    EXPECT_EQ(run.state, PhGraphRunState::Succeeded) << run.error;
    EXPECT_EQ(resultOf(run, "n"), std::to_string(i));
    EXPECT_EQ(resultOf(run, "asked"), std::to_string(i));
  }
  EXPECT_GT(most, 1) << "they ran one after another";
  server.stop();
}

TEST_F(PhGraphRunTest, AGraphCallsAnother) {
  PhGraphScene greeting;
  makeGreeting(greeting);
  const std::string path = save("Greeting", greeting);

  PhGraphScene caller;
  auto *trigger = add<PhManualTriggerNode>(caller);
  auto *call = add<PhGraphReferenceNode>(caller);
  auto *done = add<PhFlipFlopNode>(caller);
  call->setAsset(path);
  // Its pins are the graph's.
  ASSERT_NE(call->findInput("name"), nullptr);
  EXPECT_EQ(call->findInput("name")->dataType(), "string");
  ASSERT_NE(call->findOutput("result"), nullptr);
  call->findInput("name")->setValue(text("from a graph"));
  wire(caller, trigger, "fired", call, "start");
  wire(caller, call, "done", done, "in");
  caller.load();
  caller.start();
  const auto result = [&] {
    return phValueText(call->findOutput("result")->value());
  };
  caller.processNode(trigger);
  EXPECT_TRUE(eventually([&] {
    caller.update(0.01);
    return result() == "Hello from a graph";
  }));
  EXPECT_EQ(phValueText(call->findOutput("error")->value()), "");
  EXPECT_GT(done->aCount(), 0u);

  // The file changed: the next call runs the change, one that is going on as
  // the change is noticed too.
  PhGraphScene other;
  makeGreeting(other, "Bye {{name}}");
  std::this_thread::sleep_for(20ms);
  save("Greeting", other);
  caller.processNode(trigger);
  EXPECT_TRUE(eventually([&] {
    caller.update(0.01);
    return result() == "Bye from a graph";
  }));
  caller.stop();
  caller.unload();
}

TEST_F(PhGraphRunTest, CallingItselfWithoutEndFails) {
  PhGraphScene scene;
  scene.setExecution(PhGraphExecution::PerEvent);
  auto *input = add<PhGraphInputNode>(scene);
  auto *call = add<PhGraphReferenceNode>(scene);
  auto *output = add<PhGraphOutputNode>(scene);
  const std::string path = save("Loop", scene);
  call->setAsset(path);
  wire(scene, input, "started", call, "start");
  wire(scene, call, "done", output, "finish");
  save("Loop", scene);
  const PhGraphRunInfo run = finish(workflows().start(path, {}));
  EXPECT_EQ(run.state, PhGraphRunState::Failed);
  EXPECT_NE(run.error.find("deep"), std::string::npos) << run.error;
}

TEST_F(PhGraphRunTest, ARunStopsWhenAskedAndWhenItTakesTooLong) {
  // A server that answers nobody until it is let go.
  std::atomic<bool> let{false};
  PhHttpServer server;
  server.get("/slow",
             [&](const PhHttpServer::Request &, PhHttpServer::Reply &reply) {
               while (!let)
                 std::this_thread::sleep_for(5ms);
               reply.set(200, "late", "text/plain");
             });
  ASSERT_TRUE(server.start(PhEndpoint(PhIpAddress::loopback(), 0)));
  PhGraphScene scene;
  scene.setExecution(PhGraphExecution::PerEvent);
  auto *input = add<PhGraphInputNode>(scene);
  auto *request = add<PhHttpRequestNode>(scene);
  request->setUrl("http://127.0.0.1:" + std::to_string(server.port()) +
                  "/slow");
  wire(scene, input, "started", request, "trigger");
  const std::string path = save("Slow", scene);

  const std::string id = workflows().start(path, {});
  ASSERT_TRUE(eventually([&] {
    return workflows().getRun(id).state == PhGraphRunState::Running;
  }));
  std::this_thread::sleep_for(50ms);
  EXPECT_TRUE(workflows().stop(id));
  const PhGraphRunInfo stopped = finish(id);
  EXPECT_EQ(stopped.state, PhGraphRunState::Stopped);
  EXPECT_FALSE(workflows().stop(id));

  input->setTimeout(0.2);
  const PhGraphRunInfo late = runOnce(scene, {});
  EXPECT_EQ(late.state, PhGraphRunState::Stopped);
  EXPECT_NE(late.error.find("longer"), std::string::npos) << late.error;
  EXPECT_LT(late.duration, 5.0);
  let = true;
  server.stop();
}

TEST_F(PhGraphRunTest, ARequestIsAskedAgainOnlyWhenThatMayHelp) {
  std::atomic<int> busy{0};
  std::atomic<int> missing{0};
  PhHttpServer server;
  server.get("/busy",
             [&](const PhHttpServer::Request &, PhHttpServer::Reply &reply) {
               if (++busy < 3)
                 reply.set(503, "busy", "text/plain");
               else
                 reply.set(200, "there", "text/plain");
             });
  server.get("/missing",
             [&](const PhHttpServer::Request &, PhHttpServer::Reply &reply) {
               ++missing;
               reply.set(404, "no", "text/plain");
             });
  ASSERT_TRUE(server.start(PhEndpoint(PhIpAddress::loopback(), 0)));
  PhGraphScene scene;
  scene.setExecution(PhGraphExecution::PerEvent);
  auto *input = add<PhGraphInputNode>(scene);
  auto *request = add<PhHttpRequestNode>(scene);
  request->setRetries(5);
  request->setRetryDelay(0.01f);
  auto *output = add<PhGraphOutputNode>(scene);
  wire(scene, input, "started", request, "trigger");
  wire(scene, request, "response", output, "result");
  wire(scene, request, "done", output, "finish");
  const std::string base = "http://127.0.0.1:" + std::to_string(server.port());
  request->setUrl(base + "/busy");
  EXPECT_EQ(resultOf(runOnce(scene, {})), "there");
  EXPECT_EQ(busy, 3);
  request->setUrl(base + "/missing");
  const PhGraphRunInfo run = runOnce(scene, {});
  EXPECT_EQ(run.state, PhGraphRunState::Failed);
  EXPECT_NE(run.error.find("404"), std::string::npos) << run.error;
  EXPECT_EQ(missing, 1);
  server.stop();
}

TEST_F(PhGraphRunTest, AWorkflowThatIsNotThereFailsByName) {
  const PhGraphRunInfo run =
      finish(workflows().start("assets://Nowhere.asset", {}));
  EXPECT_EQ(run.state, PhGraphRunState::Failed);
  EXPECT_NE(run.error.find("Nowhere"), std::string::npos) << run.error;
}

// ----------------------------------------------------------------- Parts

namespace {

// out = a * by, a being 2 when nobody gives it; every other `go` comes out as
// `went`.
void makePart(PhGraphScene &scene, double by = 10.0) {
  auto *input = add<PhGraphInputNode>(scene);
  input->setInputs({"a (number) = 2: what to multiply", "go (pulse)"});
  auto *times = add<PhMathNode>(scene);
  times->setOperation(PhMathNode::Operation::Multiply);
  times->findInput("b")->setValue(PhVariant(by));
  auto *every = add<PhFlipFlopNode>(scene);
  auto *output = add<PhGraphOutputNode>(scene);
  output->setOutputs({"out (number)", "went (pulse)"});
  wire(scene, input, "a", times, "a");
  wire(scene, times, "out", output, "out");
  wire(scene, input, "go", every, "in");
  wire(scene, every, "a", output, "went");
}

double numberOf(const PhGraphNode *node, const char *output) {
  const auto *port = node->findOutput(output);
  return port && port->value().isValid() ? port->value().toReal() : -1.0;
}

PhGraphReferenceNode *addPart(PhGraphScene &scene, const std::string &path) {
  auto *part = add<PhGraphReferenceNode>(scene);
  part->setAsset(path);
  return part;
}

} // namespace

TEST_F(PhGraphRunTest, AGraphIsANodeOfAnother) {
  PhGraphScene inner;
  makePart(inner);
  const std::string path = save("Part", inner);

  PhGraphScene scene;
  auto *first = addPart(scene, path);
  auto *second = addPart(scene, path);
  EXPECT_EQ(first->status().severity, PhSeverity::Ok)
      << first->status().message;
  wire(scene, first, "out", second, "a");
  scene.load();
  scene.start();
  scene.update(0.01);
  // Unwired: the graph's own default, then what is set on the pin. In one
  // step, boundaries and all.
  EXPECT_EQ(numberOf(first, "out"), 20.0);
  EXPECT_EQ(numberOf(second, "out"), 200.0);
  first->findInput("a")->setValue(PhVariant(3.0));
  scene.update(0.01);
  EXPECT_EQ(numberOf(second, "out"), 300.0);

  // Saved, both are the change; the wire between them stays.
  PhGraphScene changed;
  makePart(changed, 2.0);
  std::this_thread::sleep_for(20ms);
  save("Part", changed);
  EXPECT_TRUE(eventually([&] {
    scene.update(0.01);
    return numberOf(second, "out") == 12.0;
  }));

  // What is inside is not this graph's to save.
  const PhArchive archive = scene.saveArchive();
  EXPECT_EQ(archive.find("nodes")->elements().front().find("nodes"), nullptr);
  PhGraphScene loaded;
  ASSERT_TRUE(loaded.loadArchiveText(scene.dumpArchive()));
  loaded.load();
  loaded.start();
  loaded.update(0.01);
  EXPECT_EQ(numberOf(loaded.findNode(second->getId()), "out"), 12.0);
  EXPECT_EQ(loaded.dumpArchive(), scene.dumpArchive());
  loaded.stop();
  scene.stop();
}

TEST_F(PhGraphRunTest, EveryPartHasAStateOfItsOwn) {
  PhGraphScene inner;
  makePart(inner);
  const std::string path = save("Part", inner);

  PhGraphScene scene;
  auto *trigger = add<PhManualTriggerNode>(scene);
  auto *other = add<PhManualTriggerNode>(scene);
  auto *first = addPart(scene, path);
  auto *second = addPart(scene, path);
  auto *went = add<PhFlipFlopNode>(scene);
  auto *otherWent = add<PhFlipFlopNode>(scene);
  wire(scene, trigger, "fired", first, "go");
  wire(scene, other, "fired", second, "go");
  wire(scene, first, "went", went, "in");
  wire(scene, second, "went", otherWent, "in");
  scene.load();
  scene.start();
  scene.update(0.01);
  const auto counted = [](const PhFlipFlopNode *node) {
    return node->aCount() + node->bCount();
  };
  scene.processNode(trigger);
  EXPECT_EQ(counted(went), 1u);
  scene.processNode(trigger);
  EXPECT_EQ(counted(went), 1u);
  EXPECT_EQ(counted(otherWent), 0u);
  scene.processNode(other);
  EXPECT_EQ(counted(otherWent), 1u);
  scene.processNode(trigger);
  EXPECT_EQ(counted(went), 2u);
  scene.stop();
}

TEST_F(PhGraphRunTest, APinTheGraphNoLongerHasStaysForItsWire) {
  PhGraphScene inner;
  makePart(inner);
  const std::string path = save("Part", inner);
  PhGraphScene scene;
  auto *source = add<PhMathNode>(scene);
  auto *part = addPart(scene, path);
  auto *sink = add<PhMathNode>(scene);
  wire(scene, source, "out", part, "a");
  wire(scene, part, "out", sink, "a");
  scene.load();

  // It has neither `a` nor `went` any more.
  PhGraphScene other;
  auto *input = add<PhGraphInputNode>(other);
  input->setInputs({"b (number)"});
  auto *output = add<PhGraphOutputNode>(other);
  output->setOutputs({"out (number)"});
  wire(other, input, "b", output, "out");
  std::this_thread::sleep_for(20ms);
  save("Part", other);
  EXPECT_TRUE(eventually([&] {
    scene.refreshParts();
    return part->findInput("b") != nullptr;
  }));
  EXPECT_NE(part->findInput("a"), nullptr);
  EXPECT_EQ(part->findInput("go"), nullptr);
  EXPECT_EQ(part->findOutput("went"), nullptr);
  EXPECT_EQ(sink->wiredInto("a"), part);
  EXPECT_EQ(part->status().severity, PhSeverity::Warning);
  EXPECT_NE(part->status().message.find("has: a"), std::string::npos)
      << part->status().message;

  // Its file gone altogether, it keeps its pins and says so.
  fs::remove_all(root / "assets");
  fs::create_directories(root / "assets");
  PhGraphScene again;
  ASSERT_TRUE(again.loadArchiveText(scene.dumpArchive()));
  auto *lost =
      dynamic_cast<PhGraphReferenceNode *>(again.findNode(part->getId()));
  ASSERT_NE(lost, nullptr);
  EXPECT_NE(lost->findOutput("out"), nullptr);
  ASSERT_NE(again.findNode(sink->getId()), nullptr);
  EXPECT_EQ(again.findNode(sink->getId())->wiredInto("a"), lost);
}

TEST_F(PhGraphRunTest, AGraphInsideItselfIsRefused) {
  PhGraphScene scene;
  makePart(scene);
  const std::string path = save("Self", scene);
  addPart(scene, path);
  save("Self", scene);
  PhGraphScene outer;
  auto *part = addPart(outer, path);
  // Read before it changed, perhaps.
  EXPECT_TRUE(eventually([&] {
    outer.refreshParts();
    return part->status().severity == PhSeverity::Error;
  }));
  EXPECT_NE(part->status().message.find("itself"), std::string::npos)
      << part->status().message;
}

TEST_F(PhGraphRunTest, ARunHasPartsToo) {
  PhGraphScene inner;
  makePart(inner);
  const std::string path = save("Part", inner);
  PhGraphScene failing;
  {
    auto *input = add<PhGraphInputNode>(failing);
    input->setInputs({"go (pulse)"});
    auto *request = add<PhHttpRequestNode>(failing);
    request->setUrl("http://127.0.0.1:1/");
    wire(failing, input, "go", request, "trigger");
  }
  const std::string failingPath = save("Failing", failing);

  PhGraphScene scene;
  scene.setExecution(PhGraphExecution::PerEvent);
  auto *input = add<PhGraphInputNode>(scene);
  input->setInputs({"n (number)"});
  auto *part = addPart(scene, path);
  auto *output = add<PhGraphOutputNode>(scene);
  wire(scene, input, "n", part, "a");
  wire(scene, part, "out", output, "result");
  wire(scene, input, "started", part, "go");
  wire(scene, part, "went", output, "finish");
  const std::string caller = save("Caller", scene);
  EXPECT_EQ(resultOf(finish(workflows().start(caller, json(R"({"n": 4})")))),
            "40");

  // A failure inside is the part's, as the file knows it.
  auto *bad = addPart(scene, failingPath);
  wire(scene, input, "started", bad, "go");
  save("Caller", scene);
  const PhGraphRunInfo run = finish(workflows().start(caller, {}));
  EXPECT_EQ(run.state, PhGraphRunState::Failed);
  EXPECT_EQ(run.nodeId, bad->getId());
  EXPECT_EQ(run.nodeName, "HTTP Request");

  // Nor may a part run for as long as its graph does.
  add<PhTickNode>(inner);
  std::this_thread::sleep_for(20ms);
  save("Part", inner);
  EXPECT_NE(finish(workflows().start(caller, {})).error.find("Tick"),
            std::string::npos);
}

// A pulse put off to the next step is for a node that may be gone by then.
TEST_F(PhGraphRunTest, APulseForANodeThatLeftIsDropped) {
  PhGraphScene scene;
  auto *trigger = add<PhManualTriggerNode>(scene);
  auto *first = add<PhFlipFlopNode>(scene);
  auto *second = add<PhFlipFlopNode>(scene);
  wire(scene, trigger, "fired", first, "in");
  wire(scene, trigger, "fired", first, "reset");
  wire(scene, first, "a", second, "in");
  scene.load();
  scene.start();
  scene.processNode(trigger);
  EXPECT_TRUE(scene.hasPulses());
  scene.removeNode(first);
  EXPECT_FALSE(scene.hasPulses());
  scene.update(0.01);
  scene.stop();
}

// ----------------------------------------------------------- Conversions

TEST_F(PhGraphRunTest, AGroupBecomesAGraphAndAGraphAGroup) {
  PhGraphScene scene;
  auto &commands = PhEngine::getInstance().getSubsystem<PhCommandServer>();
  auto &runs = PhEngine::getInstance().getSubsystem<PhGraphRunServer>();
  auto *source = add<PhMathNode>(scene);
  source->findInput("a")->setValue(PhVariant(1.0));
  source->findInput("b")->setValue(PhVariant(2.0));
  auto *inner = add<PhMathNode>(scene);
  inner->findInput("b")->setValue(PhVariant(5.0));
  auto *last = add<PhMathNode>(scene);
  wire(scene, source, "out", inner, "a");
  wire(scene, inner, "out", last, "a");
  scene.load();
  scene.start();
  scene.update(0.01);
  const double expected = numberOf(last, "out");
  EXPECT_EQ(numberOf(inner, "out"), 8.0);

  auto grouping = std::make_unique<PhGroupNodesCommand>(
      &scene, "", std::vector<std::string>{inner->getId()}, "Add Five");
  auto *grouper = grouping.get();
  commands.execute(std::move(grouping));
  PhGroupNode *group = grouper->group();
  ASSERT_NE(group, nullptr);
  const std::string groupId = group->getId();

  const std::string path = std::string("assets://Add Five.asset");
  const PhDiagnostic made = runs.extractGraph(group, path);
  ASSERT_EQ(made.severity, PhSeverity::Ok) << made.message;
  const auto partOf = [&]() -> PhGraphReferenceNode * {
    for (auto *node : scene.getNodes())
      if (auto *part = dynamic_cast<PhGraphReferenceNode *>(node))
        return part;
    return nullptr;
  };
  ASSERT_NE(partOf(), nullptr);
  EXPECT_EQ(scene.findNode(groupId), nullptr);
  EXPECT_EQ(partOf()->getName(), "Add Five");
  scene.update(0.01);
  EXPECT_EQ(numberOf(last, "out"), expected);
  // Another at the same place would be lost: it is refused.
  EXPECT_EQ(runs.extractGraph(group, path).severity, PhSeverity::Error);

  commands.undo();
  EXPECT_EQ(partOf(), nullptr);
  ASSERT_NE(scene.findNode(groupId), nullptr);
  scene.update(0.01);
  EXPECT_EQ(numberOf(last, "out"), expected);
  commands.redo();
  ASSERT_NE(partOf(), nullptr);

  // A version of its own.
  const std::string former = partOf()->asset();
  const PhDiagnostic copied =
      runs.duplicateGraph(partOf(), std::string("assets://Add Five 2.asset"));
  ASSERT_EQ(copied.severity, PhSeverity::Ok) << copied.message;
  EXPECT_NE(partOf()->asset(), former);
  scene.update(0.01);
  EXPECT_EQ(numberOf(last, "out"), expected);

  // And back to a group that is edited here.
  commands.execute(std::make_unique<PhUnpackGraphCommand>(partOf()));
  EXPECT_EQ(partOf(), nullptr);
  scene.update(0.01);
  EXPECT_EQ(numberOf(last, "out"), expected);
  for (auto *node : scene.getAllNodesRecursive()) {
    EXPECT_FALSE(node->isLockedInHierarchy());
    EXPECT_EQ(dynamic_cast<PhGraphInputNode *>(node), nullptr);
    EXPECT_EQ(dynamic_cast<PhGraphOutputNode *>(node), nullptr);
  }
  commands.undo();
  ASSERT_NE(partOf(), nullptr);
  scene.update(0.01);
  EXPECT_EQ(numberOf(last, "out"), expected);
  commands.clear();
  scene.stop();
}

TEST_F(PhGraphRunTest, UnpackedItKeepsWhatItsPinsHad) {
  PhGraphScene inner;
  makePart(inner);
  for (auto *node : inner.getNodes())
    if (dynamic_cast<PhGraphOutputNode *>(node))
      node->setPosition({700.0f, 40.0f});
  const std::string path = save("Part", inner);
  PhGraphScene scene;
  auto &commands = PhEngine::getInstance().getSubsystem<PhCommandServer>();
  auto *plain = addPart(scene, path);
  auto *set = addPart(scene, path);
  set->findInput("a")->setValue(PhVariant(4.0));
  for (auto *part : {plain, set})
    commands.execute(std::make_unique<PhUnpackGraphCommand>(part));
  scene.load();
  scene.start();
  scene.update(0.01);
  std::vector<double> results;
  for (auto *node : scene.getNodes()) {
    const auto *group = dynamic_cast<PhGroupNode *>(node);
    ASSERT_NE(group, nullptr);
    EXPECT_EQ(group->outputAnchor()->position().x(), 700.0f);
    results.push_back(numberOf(node, "out"));
  }
  EXPECT_EQ(results, (std::vector<double>{20.0, 40.0}));
  commands.clear();
  scene.stop();
}

TEST_F(PhGraphRunTest, ABlockOfSoundGoesThroughAPart) {
  PhGraphScene inner;
  auto *input = add<PhGraphInputNode>(inner);
  input->setInputs({"sound (audio)"});
  auto *half = add<PhAudioGainNode>(inner);
  half->setGain(0.5f);
  auto *output = add<PhGraphOutputNode>(inner);
  output->setOutputs({"sound (audio)"});
  wire(inner, input, "sound", half, "audio");
  wire(inner, half, "audio", output, "sound");
  const std::string path = save("Quieter", inner);

  PhGraphScene scene;
  auto *source = add<PhAudioGainNode>(scene);
  source->findInput("audio")->setValue(PhVariant(
      std::make_shared<PhAudioBuffer>(std::vector<float>(64, 0.8f), 1, 48000)));
  auto *part = addPart(scene, path);
  auto *after = add<PhAudioGainNode>(scene);
  wire(scene, source, "audio", part, "sound");
  wire(scene, part, "sound", after, "audio");
  scene.load();
  scene.start();
  scene.update(0.01);
  // In the one step: a frame late at each edge of a part would be heard.
  const auto heard = after->findOutput("audio")->value().getAs<PhAudioBuffer>();
  ASSERT_TRUE(heard && heard->isValid());
  EXPECT_FLOAT_EQ(heard->samples()[0], 0.4f);
  scene.stop();
}

// As a group of signal nodes does: Mix Input and Signal Output are its edges.
TEST_F(PhGraphRunTest, APartOfSignalNodesIsOneStepOfTheChain) {
  PhGraphScene inner;
  add<PhGraphInputNode>(inner)->setInputs({"in (signal)"});
  add<PhGraphOutputNode>(inner)->setOutputs({"out (signal)"});
  auto *from = add<PhSignalMixInputNode>(inner);
  auto *quarter = add<PhSignalConstantNode>(inner);
  quarter->setValue(0.25f);
  auto *multiply = add<PhSignalMultiplyNode>(inner);
  auto *to = add<PhSignalOutputNode>(inner);
  wire(inner, from, "out", multiply, "a");
  wire(inner, quarter, "out", multiply, "b");
  wire(inner, multiply, "out", to, "in");
  const std::string path = save("Quarter", inner);

  PhGraphScene scene;
  auto *mix = add<PhSignalMixInputNode>(scene);
  auto *part = addPart(scene, path);
  auto *out = add<PhSignalOutputNode>(scene);
  wire(scene, mix, "out", part, "in");
  wire(scene, part, "out", out, "in");
  PhAudioProcessSetup setup;
  setup.inputChannels = 1;
  setup.outputChannels = 1;
  setup.blockSize = 64;
  const PhSignalChainBuild build =
      phBuildSignalChain(scene.rootContainer(), setup);
  ASSERT_TRUE(build.error.empty()) << build.error;
  ASSERT_NE(build.chain, nullptr);
  std::vector<float> io(4, 1.0f);
  build.chain->processInterleaved(io.data(), 1, 4);
  EXPECT_FLOAT_EQ(io[0], 0.25f);
}

TEST_F(PhGraphRunTest, WhatIsInAPartIsChangedInItsOwnGraph) {
  PhGraphScene inner;
  makePart(inner);
  const std::string path = save("Part", inner);
  PhGraphScene scene;
  auto &commands = PhEngine::getInstance().getSubsystem<PhCommandServer>();
  auto *part = addPart(scene, path);
  EXPECT_FALSE(part->isLockedInHierarchy());
  const size_t count = part->container().getNodeCount();
  ASSERT_GT(count, 0u);
  PhGraphNode *inside = part->container().getNodes().front();
  EXPECT_TRUE(inside->isLockedInHierarchy());
  EXPECT_TRUE(inside->isPropertyLocked("name"));

  EXPECT_NE(PhCreateGraphNodeCommand(&scene, "MathNode", 0, 0, part->getId())
                .whyNot(),
            "");
  commands.execute(std::make_unique<PhRemoveGraphNodeCommand>(&scene, inside,
                                                              part->getId()));
  commands.execute(
      std::make_unique<PhUngroupNodesCommand>(&scene, "", part->getId()));
  EXPECT_EQ(part->container().getNodeCount(), count);
  EXPECT_EQ(scene.getNodeCount(), 1u);
  EXPECT_FALSE(commands.canUndo());
}

TEST_F(PhGraphRunTest, AWorkflowIsMadeReadyToRun) {
  auto &assets = PhEngine::getInstance().getSubsystem<PhAssetServer>();
  const std::string path = std::string("assets://New Workflow.asset");
  EXPECT_FALSE(assets.createAsset("GraphScene", path, "", "Nonsense"));
  ASSERT_TRUE(assets.createAsset("GraphScene", path, "", "Workflow"));
  auto &runs = PhEngine::getInstance().getSubsystem<PhGraphRunServer>();
  const std::string id = runs.start(path, json(R"({"text": "hi"})"));
  const PhGraphRunInfo run = finish(id);
  EXPECT_EQ(run.state, PhGraphRunState::Succeeded) << run.error;
  EXPECT_EQ(resultOf(run), "hi");

  // Dropped on a graph, it is a node of it.
  auto &drops = PhEngine::getInstance().getSubsystem<PhDropServer>();
  const PhDropPayload payload{.kind = PhDropPayload::Kind::Asset,
                              .typeName = "GraphScene",
                              .path = path};
  EXPECT_TRUE(drops.canAccept(PhDropTarget::SceneGraph, payload));
  auto outcome = drops.resolve(PhDropTarget::SceneGraph, payload);
  ASSERT_NE(outcome.graphNode, nullptr);
  EXPECT_EQ(outcome.graphNode->getName(), "New Workflow");
  PhGraphScene scene;
  auto *node = scene.addNode(std::move(outcome.graphNode));
  EXPECT_NE(node->findInput("start"), nullptr);
  EXPECT_NE(node->findInput("text"), nullptr);
}
