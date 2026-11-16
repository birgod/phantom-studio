#include "ai/PhMcpServer.hpp"
#include "ai/PhToolCatalog.hpp"
#include "core/PhObject.hpp"
#include "network/PhHttpClient.hpp"
#include "network/PhJsonRpcPeer.hpp"
#include "reflection/PhMethodInfo.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"

#include <algorithm>
#include <memory>
#include <mutex>
#include <string>
#include <thread>

#include <gtest/gtest.h>
#include <nlohmann/json.hpp>

using Json = nlohmann::json;

namespace {

// A reflected, id-addressable object the MCP tools can drive over HTTP.
class HttpWidget : public PhObject {
public:
  int value = 0;
};

void registerHttpWidget() {
  static std::once_flag once;
  std::call_once(once, [] {
    PhTypeInfo *type = PhTypeRegistry::registerType<HttpWidget>("HttpWidget");
    PhPropertyInfo value;
    value.setName("value");
    value.setGetter([](void *obj) {
      return PhVariant(static_cast<HttpWidget *>(obj)->value);
    });
    value.setSetter([](void *obj, const PhVariant &v) {
      static_cast<HttpWidget *>(obj)->value = v.toInt32();
    });
    type->addProperty(std::move(value));
  });
}

std::string loopbackUrl(uint16_t port) {
  return "http://127.0.0.1:" + std::to_string(port);
}

struct McpHttpFixture : ::testing::Test {
  PhMcpServer server;
  std::shared_ptr<HttpWidget> widget;

  void SetUp() override {
    registerHttpWidget();
    server.initialize();
    ASSERT_TRUE(server.serveHttp(0)); // ephemeral port
    ASSERT_NE(server.httpPort(), 0);
    widget = std::make_shared<HttpWidget>();
  }

  void TearDown() override { server.stop(); }

  Json rpc(const Json &message) {
    PhHttpClient client(loopbackUrl(server.httpPort()));
    auto res = client.post("/mcp", message.dump(), "application/json");
    EXPECT_EQ(res.status, 200) << res.body;
    return Json::parse(res.body);
  }
};

} // namespace

TEST_F(McpHttpFixture, InitializeOverHttp) {
  Json res = rpc({{"jsonrpc", "2.0"},
                  {"id", 1},
                  {"method", "initialize"},
                  {"params", {{"protocolVersion", "2025-06-18"}}}});
  ASSERT_TRUE(res.contains("result")) << res.dump();
  EXPECT_EQ(res["result"]["serverInfo"]["name"], "PhantomStudio");
}

TEST_F(McpHttpFixture, ToolsListOverHttp) {
  Json res = rpc({{"jsonrpc", "2.0"},
                  {"id", 2},
                  {"method", "tools/list"},
                  {"params", {}}});
  ASSERT_TRUE(res.contains("result")) << res.dump();
  EXPECT_FALSE(res["result"]["tools"].empty());
}

TEST_F(McpHttpFixture, ToolsCallMutatesLiveObject) {
  Json res = rpc({{"jsonrpc", "2.0"},
                  {"id", 3},
                  {"method", "tools/call"},
                  {"params",
                   {{"name", "object_set"},
                    {"arguments",
                     {{"object", widget->getId()},
                      {"property", "value"},
                      {"value", 99}}}}}});
  ASSERT_TRUE(res.contains("result")) << res.dump();
  EXPECT_FALSE(res["result"]["isError"].get<bool>());
  EXPECT_EQ(widget->value, 99);
}

TEST_F(McpHttpFixture, DispatcherRunsToolOnDesignatedThread) {
  std::thread::id toolThread;
  std::thread::id dispatchThread;
  server.setDispatcher([&](std::function<void()> task) {
    dispatchThread = std::this_thread::get_id();
    task(); // synchronous
  });
  server.catalog().add({"thread_probe", "Report the thread it runs on.",
                        Json{{"type", "object"}}, [&](const Json &) {
                          toolThread = std::this_thread::get_id();
                          return Json{{"ok", true}};
                        }});

  Json res = rpc(
      {{"jsonrpc", "2.0"},
       {"id", 4},
       {"method", "tools/call"},
       {"params", {{"name", "thread_probe"}, {"arguments", Json::object()}}}});
  ASSERT_TRUE(res.contains("result")) << res.dump();
  EXPECT_EQ(toolThread, dispatchThread);
}

TEST_F(McpHttpFixture, AuthTokenEnforced) {
  server.setAuthToken("secret");
  PhHttpClient client(loopbackUrl(server.httpPort()));
  const std::string body = R"({"jsonrpc":"2.0","id":1,"method":"ping"})";

  auto unauth = client.post("/mcp", body, "application/json");
  EXPECT_EQ(unauth.status, 401);

  auto wrong = client.post("/mcp", body, "application/json",
                           {{"Authorization", "Bearer nope"}});
  EXPECT_EQ(wrong.status, 401);

  auto ok = client.post("/mcp", body, "application/json",
                        {{"Authorization", "Bearer secret"}});
  EXPECT_EQ(ok.status, 200);
}

TEST_F(McpHttpFixture, ToolAllowlistFilters) {
  server.setToolAllowlist({"object_get"});

  Json list = rpc({{"jsonrpc", "2.0"},
                   {"id", 1},
                   {"method", "tools/list"},
                   {"params", {}}});
  ASSERT_TRUE(list.contains("result")) << list.dump();
  EXPECT_EQ(list["result"]["tools"].size(), 1u);
  EXPECT_EQ(list["result"]["tools"][0]["name"], "object_get");

  // A registered-but-disallowed tool is rejected as unknown.
  Json call = rpc({{"jsonrpc", "2.0"},
                   {"id", 2},
                   {"method", "tools/call"},
                   {"params",
                    {{"name", "object_call"},
                     {"arguments", {{"object", "x"}, {"method", "y"}}}}}});
  ASSERT_TRUE(call.contains("error")) << call.dump();
  EXPECT_EQ(call["error"]["code"].get<int>(), PhJsonRpcPeer::kMethodNotFound);
}

TEST_F(McpHttpFixture, NotificationGetsNoResultBody) {
  PhHttpClient client(loopbackUrl(server.httpPort()));
  auto res = client.post(
      "/mcp",
      Json{{"jsonrpc", "2.0"}, {"method", "notifications/initialized"}}.dump(),
      "application/json");
  EXPECT_EQ(res.status, 202);
  EXPECT_TRUE(res.body.empty());
}

// An agent's own tool is listed and answered only for requests naming that
// agent, even with the header lowercased; other clients never see it, and it
// does not run through the dispatcher.
TEST_F(McpHttpFixture, AgentToolsAnswerOnlyTheAgentThatRegistered) {
  int dispatched = 0;
  server.setDispatcher([&](const std::function<void()> &execute) {
    ++dispatched;
    execute();
  });
  Json received;
  PhMcpServer::AgentTool tool;
  tool.spec = {{"name", "agent_probe"},
               {"description", ""},
               {"inputSchema", {{"type", "object"}}}};
  tool.call = [&](const Json &args) {
    received = args;
    return Json{{"content", {{{"type", "text"}, {"text", "answered"}}}},
                {"isError", false}};
  };
  server.registerAgent("agent-1", {{tool}, {}});

  PhHttpClient client(loopbackUrl(server.httpPort()));
  auto post = [&](const Json &message, PhHttpClient::Headers headers) {
    auto res = client.post("/mcp", message.dump(), "application/json", headers);
    EXPECT_EQ(res.status, 200) << res.body;
    return Json::parse(res.body);
  };
  auto listsProbe = [](const Json &res) {
    for (const auto &tool : res["result"]["tools"])
      if (tool["name"] == "agent_probe")
        return true;
    return false;
  };
  const Json list = {{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/list"}};
  const Json call = {
      {"jsonrpc", "2.0"},
      {"id", 2},
      {"method", "tools/call"},
      {"params", {{"name", "agent_probe"}, {"arguments", {{"x", 1}}}}}};

  EXPECT_FALSE(listsProbe(post(list, {})));
  EXPECT_TRUE(listsProbe(post(list, {{"x-phantom-agent", "agent-1"}})));
  EXPECT_TRUE(post(call, {}).contains("error"));

  const Json answer = post(call, {{"x-phantom-agent", "agent-1"}});
  EXPECT_EQ(answer["result"]["content"][0]["text"], "answered");
  EXPECT_EQ(received["x"], 1);
  EXPECT_EQ(dispatched, 0);

  server.unregisterAgent("agent-1");
  EXPECT_TRUE(post(list, {{"x-phantom-agent", "agent-1"}}).contains("error"));
}

// An agent that is only given its own tools does not see the catalog, and
// cannot call into it by name either.
TEST_F(McpHttpFixture, AnAgentWithoutTheCatalogSeesOnlyItsOwnTools) {
  PhMcpServer::AgentTool tool;
  tool.spec = {{"name", "own_probe"}, {"inputSchema", {{"type", "object"}}}};
  tool.call = [](const Json &) { return PhMcpServer::toolResult(Json(1)); };
  PhMcpServer::AgentHooks hooks;
  hooks.tools = {tool};
  hooks.catalog = false;
  server.registerAgent("own-only", std::move(hooks));

  PhHttpClient client(loopbackUrl(server.httpPort()));
  const PhHttpClient::Headers agent = {{PhMcpServer::kAgentHeader, "own-only"}};
  auto post = [&](const Json &message) {
    auto res = client.post("/mcp", message.dump(), "application/json", agent);
    EXPECT_EQ(res.status, 200) << res.body;
    return Json::parse(res.body);
  };
  const Json list =
      post({{"jsonrpc", "2.0"}, {"id", 1}, {"method", "tools/list"}});
  ASSERT_EQ(list["result"]["tools"].size(), 1u);
  EXPECT_EQ(list["result"]["tools"][0]["name"], "own_probe");
  const Json call = post({{"jsonrpc", "2.0"},
                          {"id", 2},
                          {"method", "tools/call"},
                          {"params",
                           {{"name", "object_get"},
                            {"arguments", {{"object", widget->getId()}}}}}});
  EXPECT_TRUE(call.contains("error")) << call.dump();
  server.unregisterAgent("own-only");
}

TEST_F(McpHttpFixture, ToolCallGateRunsBeforeDispatcherAndExpiresWithAgent) {
  int dispatched = 0;
  bool allow = false;
  server.setDispatcher([&](const std::function<void()> &execute) {
    ++dispatched;
    execute();
  });
  server.registerAgent(
      "cli-agent",
      {{},
       [&](const std::string &name, const Json &args,
           const std::function<Json()> &execute) {
         EXPECT_EQ(name, "object_set");
         EXPECT_EQ(args["value"], 99);
         if (allow)
           return execute();
         return Json{{"content", {{{"type", "text"}, {"text", "rejected"}}}},
                     {"isError", true}};
       }});
  PhHttpClient client(loopbackUrl(server.httpPort()));
  const Json request = {{"jsonrpc", "2.0"},
                        {"id", 1},
                        {"method", "tools/call"},
                        {"params",
                         {{"name", "object_set"},
                          {"arguments",
                           {{"object", widget->getId()},
                            {"property", "value"},
                            {"value", 99}}}}}};
  const auto call = [&] {
    const auto response =
        client.post("/mcp", request.dump(), "application/json",
                    {{PhMcpServer::kAgentHeader, "cli-agent"}});
    EXPECT_EQ(response.status, 200);
    return Json::parse(response.body);
  };
  EXPECT_TRUE(call()["result"]["isError"]);
  EXPECT_EQ(dispatched, 0);
  EXPECT_EQ(widget->value, 0);
  allow = true;
  EXPECT_FALSE(call()["result"]["isError"]);
  EXPECT_EQ(dispatched, 1);
  EXPECT_EQ(widget->value, 99);
  server.unregisterAgent("cli-agent");
  EXPECT_TRUE(call().contains("error"));
  EXPECT_EQ(dispatched, 1);
}

// An endpoint that only lets a caller look (the runtime's, by default): the
// edits are not listed and are refused, looking still works, and methods are
// a switch of their own.
TEST_F(McpHttpFixture, AnEndpointThatOnlyLooksRefusesEdits) {
  widget->value = 5;
  server.setAccess({false, false});
  const auto names = [&] {
    std::vector<std::string> out;
    const Json reply = rpc({{"jsonrpc", "2.0"},
                            {"id", 10},
                            {"method", "tools/list"},
                            {"params", {}}});
    for (const auto &tool : reply["result"]["tools"])
      out.push_back(tool["name"]);
    return out;
  };
  const auto listed = names();
  const auto has = [&](const std::string &name) {
    return std::find(listed.begin(), listed.end(), name) != listed.end();
  };
  EXPECT_TRUE(has("object_get")) << ::testing::PrintToString(listed);
  EXPECT_FALSE(has("object_set"));
  EXPECT_FALSE(has("command_execute"));

  const auto call = [&](const std::string &tool, const Json &arguments) {
    return rpc(
        {{"jsonrpc", "2.0"},
         {"id", 11},
         {"method", "tools/call"},
         {"params", {{"name", tool}, {"arguments", arguments}}}})["result"];
  };
  Json set =
      call("object_set",
           {{"object", widget->getId()}, {"property", "value"}, {"value", 99}});
  EXPECT_TRUE(set["isError"].get<bool>()) << set.dump();
  EXPECT_NE(set.dump().find("not allowed"), std::string::npos) << set.dump();
  EXPECT_EQ(widget->value, 5);
  Json get =
      call("object_get", {{"object", widget->getId()}, {"property", "value"}});
  EXPECT_FALSE(get["isError"].get<bool>()) << get.dump();

  const Json method = {{"object", widget->getId()}, {"method", "poke"}};
  EXPECT_NE(call("object_call", method).dump().find("not allowed"),
            std::string::npos);
  server.setAccess({true, false});
  EXPECT_EQ(call("object_call", method).dump().find("not allowed"),
            std::string::npos);
}
