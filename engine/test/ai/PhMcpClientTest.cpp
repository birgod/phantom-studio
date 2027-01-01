#include "ai/PhMcpClient.hpp"

#include "ai/PhMcpServer.hpp"
#include "ai/PhToolCatalog.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/nodes/ai/PhMcpCallNode.hpp"
#include "resource/ai/PhMcpConnectionResource.hpp"
#include "scene/graph/PhGraphScene.hpp"

#include <chrono>
#include <functional>
#include <string>
#include <thread>
#include <utility>

#include <gtest/gtest.h>

using Json = PhArchive;

namespace {

#ifndef PH_TEST_PYTHON
#define PH_TEST_PYTHON "python3"
#endif

// An MCP server over stdio, as small as one can be: says something on stdout
// that is not a message first, has an `echo` tool and a `quit` one that ends
// it, and says its tools changed after each call.
constexpr const char *kStdioServer = R"PY(
import json, sys
print("starting up", flush=True)
def send(m): print(json.dumps(m), flush=True)
for line in sys.stdin:
    m = json.loads(line)
    method, id = m.get("method"), m.get("id")
    if method == "initialize":
        send({"jsonrpc": "2.0", "id": id, "result": {"protocolVersion": "2025-06-18",
              "capabilities": {"tools": {"listChanged": True}}, "serverInfo": {"name": "fake"}}})
    elif method == "tools/list":
        send({"jsonrpc": "2.0", "id": id, "result": {"tools": [
              {"name": "echo", "description": "Says it back.", "annotations": {"readOnlyHint": True},
               "inputSchema": {"type": "object", "properties": {"text": {"type": "string"}}}},
              {"name": "quit", "inputSchema": {"type": "object"}}]}})
    elif method == "tools/call":
        name, args = m["params"]["name"], m["params"].get("arguments", {})
        if name == "quit":
            sys.exit(0)
        send({"jsonrpc": "2.0", "id": id, "result": {"content": [{"type": "text", "text": args.get("text", "")}]}})
        send({"jsonrpc": "2.0", "method": "notifications/tools/list_changed"})
    elif id is not None:
        send({"jsonrpc": "2.0", "id": id, "error": {"code": -32601, "message": "no " + method}})
)PY";

PhMcpEndpoint stdioServer() {
  PhMcpEndpoint endpoint;
  endpoint.transport = PhMcpEndpoint::Transport::Stdio;
  endpoint.command = PH_TEST_PYTHON;
  endpoint.arguments = {"-c", kStdioServer};
  endpoint.timeout = 20;
  return endpoint;
}

// Phantom's own MCP server, over HTTP, with two tools of the test's.
struct HttpServer : ::testing::Test {
  PhMcpServer server;

  void SetUp() override {
    server.initialize();
    server.catalog().add(
        {"add", "Adds a and b.",
         Json::object(
             {{"type", "object"},
              {"properties",
               Json::object({{"a", Json::object({{"type", "number"}})},
                             {"b", Json::object({{"type", "number"}})}})}}),
         [](const Json &args) {
           return Json::object(
               {{"sum", args["a"].asDouble() + args["b"].asDouble()}});
         }});
    server.catalog().add(
        {"break", "Fails.", Json::object({{"type", "object"}}),
         [](const Json &) -> Json { throw std::runtime_error("it broke"); }});
    ASSERT_TRUE(server.serveHttp(0));
  }
  void TearDown() override { server.stop(); }

  PhMcpEndpoint endpoint() const {
    PhMcpEndpoint endpoint;
    endpoint.transport = PhMcpEndpoint::Transport::Http;
    endpoint.url =
        "http://127.0.0.1:" + std::to_string(server.httpPort()) + "/mcp";
    endpoint.timeout = 10;
    return endpoint;
  }
};

} // namespace

TEST_F(HttpServer, ListsAndCallsTheToolsOfAServerAtAnAddress) {
  PhMcpClient client(endpoint());
  std::string error;
  ASSERT_TRUE(client.connect(error)) << error;
  EXPECT_EQ(client.serverName(), "PhantomStudio");
  const auto tools = client.tools(error);
  ASSERT_TRUE(error.empty()) << error;
  bool found = false;
  for (const auto &tool : tools)
    found =
        found || (tool.name == "add" && tool.description == "Adds a and b.");
  EXPECT_TRUE(found);

  const Json result =
      client.call("add", Json::object({{"a", 2}, {"b", 3}}), error);
  ASSERT_TRUE(error.empty()) << error;
  EXPECT_FALSE(result.value("isError", false));
  EXPECT_EQ(phMcpResultValue(result)["sum"].asDouble(), 5.0);
}

TEST_F(HttpServer, AToolThatFailsAnswersWithIsError) {
  PhMcpClient client(endpoint());
  std::string error;
  const Json result = client.call("break", Json::object(), error);
  ASSERT_TRUE(error.empty()) << error;
  EXPECT_TRUE(result.value("isError", false));
  EXPECT_NE(phMcpResultText(result).find("it broke"), std::string::npos);
}

TEST_F(HttpServer, AServerThatIsNotThereIsSaidAtOnce) {
  PhMcpEndpoint nowhere = endpoint();
  server.stop();
  PhMcpClient client(nowhere);
  std::string error;
  const auto started = std::chrono::steady_clock::now();
  EXPECT_FALSE(client.connect(error));
  EXPECT_NE(error.find("no answer"), std::string::npos) << error;
  EXPECT_LT(std::chrono::steady_clock::now() - started,
            std::chrono::seconds(8)); // not the timeout
}

TEST_F(HttpServer, TheAssetAllowsOnlyTheToolsItNames) {
  PhMcpConnectionResource asset;
  asset.setTransport(PhMcpTransport::Http);
  asset.setUrl(endpoint().url);
  asset.setAllowedTools({"add"});
  const Json tested = Json::fromJson(asset.test());
  ASSERT_TRUE(tested.value("ok", false)) << tested.toJson();
  ASSERT_EQ(tested["tools"].size(), 1u);
  EXPECT_EQ(tested["tools"][0].asString(), "add");
  EXPECT_EQ(asset.status().severity, PhSeverity::Ok);
  // The asset chooses from all the server has, a node from what it allows.
  const std::string all = "\n" + asset.toolOptions() + "\n";
  EXPECT_NE(all.find("\nbreak\n"), std::string::npos) << "one a line: " << all;
  EXPECT_NE(all.find("\nadd\n"), std::string::npos);
  EXPECT_EQ(asset.allowedToolOptions(), "add");

  const Json sum = Json::fromJson(asset.callTool("add", R"({"a": 1, "b": 1})"));
  EXPECT_EQ(phMcpResultValue(sum)["sum"].asDouble(), 2.0);
  EXPECT_TRUE(Json::fromJson(asset.callTool("break", "{}")).has("error"));
}

TEST(PhMcpClient, SpeaksToAProgramOverItsStdio) {
  PhMcpClient client(stdioServer());
  std::string error;
  ASSERT_TRUE(client.connect(error)) << error;
  EXPECT_EQ(client.serverName(), "fake");
  auto tools = client.tools(error);
  ASSERT_EQ(tools.size(), 2u) << error;
  EXPECT_EQ(tools[0].name, "echo");
  EXPECT_TRUE(tools[0].readOnly);

  const Json said =
      client.call("echo", Json::object({{"text", "hello"}}), error);
  ASSERT_TRUE(error.empty()) << error;
  EXPECT_EQ(phMcpResultValue(said).asString(), "hello");
  // It said its tools changed: they are listed again.
  for (int i = 0; i < 100; ++i) {
    tools = client.tools(error);
    std::this_thread::sleep_for(std::chrono::milliseconds(10));
  }
  EXPECT_EQ(tools.size(), 2u);
}

TEST(PhMcpClient, AProgramThatEndedIsStartedAgain) {
  PhMcpEndpoint endpoint = stdioServer();
  endpoint.timeout = 2;
  PhMcpClient client(endpoint);
  std::string error;
  client.call("quit", Json::object(), error);
  EXPECT_FALSE(error.empty()); // it ended without answering
  for (int i = 0; i < 100 && client.connected(); ++i)
    std::this_thread::sleep_for(std::chrono::milliseconds(20));
  error.clear();
  const Json said =
      client.call("echo", Json::object({{"text", "again"}}), error);
  ASSERT_TRUE(error.empty()) << error;
  EXPECT_EQ(phMcpResultValue(said).asString(), "again");
}

TEST(PhMcpClient, AProgramThatCannotStartSaysSo) {
  PhMcpEndpoint endpoint;
  endpoint.command = "phantom-no-such-program";
  PhMcpClient client(endpoint);
  std::string error;
  EXPECT_FALSE(client.connect(error));
  EXPECT_FALSE(error.empty());
}

TEST(PhMcpClient, AnAnswersValueIsItsStructuredContentOrItsText) {
  EXPECT_EQ(phMcpResultValue(Json::fromJson(
                R"({"content": [{"type": "text", "text": "{\"a\": 1}"}],
                    "structuredContent": {"b": 2}})"))["b"]
                .asInt(),
            2);
  EXPECT_EQ(
      phMcpResultValue(Json::fromJson(
          R"({"content": [{"type": "text", "text": "{\"a\": 1}"}]})"))["a"]
          .asInt(),
      1);
  const Json two = phMcpResultValue(Json::fromJson(
      R"({"content": [{"type": "text", "text": "one"},
                      {"type": "image", "data": "x"},
                      {"type": "text", "text": "two"}]})"));
  ASSERT_TRUE(two.isArray());
  EXPECT_EQ(two[1].asString(), "two");
  EXPECT_TRUE(phMcpResultValue(Json::fromJson(R"({"content": []})")).isNull());
}

namespace {
// Pulses from inside a step when told to, as a trigger does.
class Start : public PhGraphNode {
public:
  bool due = false;
  Start() { addExecOutput("out"); }
  void process() override {
    if (std::exchange(due, false))
      trigger("out");
  }
};

// Counts the pulses that reach it.
class Counter : public PhGraphNode {
public:
  int count = 0;
  Counter() {
    setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
    addExecInput("in");
  }
  void process() override { ++count; }
};
} // namespace

// One call from a graph: the arguments are the node's JSON with its holes
// filled, the answer's value is on `result`, and a tool that fails fires
// `failed` with what it said.
TEST_F(HttpServer, AnMcpCallNodeCallsAToolWithItsArguments) {
  auto asset = std::make_shared<PhMcpConnectionResource>();
  asset->setTransport(PhMcpTransport::Http);
  asset->setUrl(endpoint().url);
  PhGraphScene scene;
  auto call = std::make_shared<PhMcpCallNode>();
  auto start = std::make_shared<Start>();
  auto done = std::make_shared<Counter>();
  auto failed = std::make_shared<Counter>();
  for (const std::shared_ptr<PhGraphNode> &node :
       std::initializer_list<std::shared_ptr<PhGraphNode>>{call, start, done,
                                                           failed})
    scene.graph().addNode(node);
  call->setServer(PhRef<PhMcpConnectionResource>(asset));
  call->setTool("add");
  call->setArguments(R"({"a": {{a}}, "b": 3})");
  ASSERT_TRUE(scene.graph().connectByPortNames(start.get(), "out", call.get(),
                                               "trigger"));
  ASSERT_TRUE(
      scene.graph().connectByPortNames(call.get(), "done", done.get(), "in"));
  ASSERT_TRUE(scene.graph().connectByPortNames(call.get(), "failed",
                                               failed.get(), "in"));
  scene.start();
  const auto runUntil = [&](const std::function<bool()> &over) {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::seconds(10);
    while (std::chrono::steady_clock::now() < deadline) {
      scene.update(0.016);
      if (over())
        return true;
      std::this_thread::sleep_for(std::chrono::milliseconds(2));
    }
    return false;
  };

  call->findInput("a")->setValue(PhVariant(int64_t(4)));
  start->due = true;
  ASSERT_TRUE(runUntil([&] { return done->count + failed->count > 0; }));
  ASSERT_EQ(failed->count, 0) << call->findOutput("error")->value().toString();
  EXPECT_EQ(
      Json::fromVariant(call->findOutput("result")->value())["sum"].asDouble(),
      7.0);

  call->setTool("break");
  start->due = true;
  ASSERT_TRUE(runUntil([&] { return failed->count > 0; }));
  EXPECT_NE(call->findOutput("error")->value().toString().find("it broke"),
            std::string::npos)
      << call->findOutput("error")->value().toString();
  scene.stop();
}
