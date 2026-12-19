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

using Json = PhArchive;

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
      return true;
    });
    type->addProperty(std::move(value));
  });
}

std::string loopbackUrl(uint16_t port) {
  return "http://127.0.0.1:" + std::to_string(port);
}

// A JSON-RPC request; with no id, a notification.
Json request(const char *method, Json params = Json(), Json id = 1) {
  Json message = Json::object({{"jsonrpc", "2.0"}});
  if (!id.isNull())
    message["id"] = std::move(id);
  message["method"] = method;
  if (!params.isNull())
    message["params"] = std::move(params);
  return message;
}

Json toolCall(const std::string &name, Json arguments) {
  return Json::object({{"name", name}, {"arguments", std::move(arguments)}});
}

Json textResult(const char *text, bool isError) {
  return Json::object(
      {{"content",
        Json::array({Json::object({{"type", "text"}, {"text", text}})})},
       {"isError", isError}});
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
    auto res = client.post("/mcp", message.toJson(), "application/json");
    EXPECT_EQ(res.status, 200) << res.body;
    return Json::fromJson(res.body);
  }
};

} // namespace

TEST_F(McpHttpFixture, InitializeOverHttp) {
  const Json res = rpc(
      request("initialize", Json::object({{"protocolVersion", "2025-06-18"}})));
  ASSERT_TRUE(res.has("result")) << res.toJson();
  EXPECT_EQ(res["result"]["serverInfo"]["name"], "PhantomStudio");
}

TEST_F(McpHttpFixture, ToolsListOverHttp) {
  const Json res = rpc(request("tools/list", Json::object(), 2));
  ASSERT_TRUE(res.has("result")) << res.toJson();
  EXPECT_FALSE(res["result"]["tools"].empty());
}

TEST_F(McpHttpFixture, ToolsCallMutatesLiveObject) {
  const Json res =
      rpc(request("tools/call",
                  toolCall("object_set", Json::object({{"object", widget->id()},
                                                       {"property", "value"},
                                                       {"value", 99}})),
                  3));
  ASSERT_TRUE(res.has("result")) << res.toJson();
  EXPECT_FALSE(res["result"]["isError"].asBool());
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
                        Json::object({{"type", "object"}}), [&](const Json &) {
                          toolThread = std::this_thread::get_id();
                          return Json::object({{"ok", true}});
                        }});

  const Json res =
      rpc(request("tools/call", toolCall("thread_probe", Json::object()), 4));
  ASSERT_TRUE(res.has("result")) << res.toJson();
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

  const Json list = rpc(request("tools/list", Json::object()));
  ASSERT_TRUE(list.has("result")) << list.toJson();
  EXPECT_EQ(list["result"]["tools"].size(), 1u);
  EXPECT_EQ(list["result"]["tools"][0]["name"], "object_get");

  // A registered-but-disallowed tool is rejected as unknown.
  const Json call = rpc(request(
      "tools/call",
      toolCall("object_call", Json::object({{"object", "x"}, {"method", "y"}})),
      2));
  ASSERT_TRUE(call.has("error")) << call.toJson();
  EXPECT_EQ(call["error"]["code"].as<int>(), PhJsonRpcPeer::kMethodNotFound);
}

TEST_F(McpHttpFixture, NotificationGetsNoResultBody) {
  PhHttpClient client(loopbackUrl(server.httpPort()));
  auto res = client.post(
      "/mcp", request("notifications/initialized", Json(), Json()).toJson(),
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
  tool.spec =
      Json::object({{"name", "agent_probe"},
                    {"description", ""},
                    {"inputSchema", Json::object({{"type", "object"}})}});
  tool.call = [&](const Json &args) {
    received = args;
    return textResult("answered", false);
  };
  server.registerAgent("agent-1", {{tool}, {}});

  PhHttpClient client(loopbackUrl(server.httpPort()));
  auto post = [&](const Json &message, PhHttpClient::Headers headers) {
    auto res =
        client.post("/mcp", message.toJson(), "application/json", headers);
    EXPECT_EQ(res.status, 200) << res.body;
    return Json::fromJson(res.body);
  };
  auto listsProbe = [](const Json &res) {
    for (const auto &tool : res["result"]["tools"].elements())
      if (tool["name"] == "agent_probe")
        return true;
    return false;
  };
  const Json list = request("tools/list");
  const Json call = request(
      "tools/call", toolCall("agent_probe", Json::object({{"x", 1}})), 2);

  EXPECT_FALSE(listsProbe(post(list, {})));
  EXPECT_TRUE(listsProbe(post(list, {{"x-phantom-agent", "agent-1"}})));
  EXPECT_TRUE(post(call, {}).has("error"));

  const Json answer = post(call, {{"x-phantom-agent", "agent-1"}});
  EXPECT_EQ(answer["result"]["content"][0]["text"], "answered");
  EXPECT_EQ(received["x"], 1);
  EXPECT_EQ(dispatched, 0);

  server.unregisterAgent("agent-1");
  EXPECT_TRUE(post(list, {{"x-phantom-agent", "agent-1"}}).has("error"));
}

// An agent that is only given its own tools does not see the catalog, and
// cannot call into it by name either.
TEST_F(McpHttpFixture, AnAgentWithoutTheCatalogSeesOnlyItsOwnTools) {
  PhMcpServer::AgentTool tool;
  tool.spec =
      Json::object({{"name", "own_probe"},
                    {"inputSchema", Json::object({{"type", "object"}})}});
  tool.call = [](const Json &) { return PhMcpServer::toolResult(Json(1)); };
  PhMcpServer::AgentHooks hooks;
  hooks.tools = {tool};
  hooks.catalog = false;
  server.registerAgent("own-only", std::move(hooks));

  PhHttpClient client(loopbackUrl(server.httpPort()));
  const PhHttpClient::Headers agent = {{PhMcpServer::kAgentHeader, "own-only"}};
  auto post = [&](const Json &message) {
    auto res = client.post("/mcp", message.toJson(), "application/json", agent);
    EXPECT_EQ(res.status, 200) << res.body;
    return Json::fromJson(res.body);
  };
  const Json list = post(request("tools/list"));
  ASSERT_EQ(list["result"]["tools"].size(), 1u);
  EXPECT_EQ(list["result"]["tools"][0]["name"], "own_probe");
  const Json call = post(request(
      "tools/call",
      toolCall("object_get", Json::object({{"object", widget->id()}})), 2));
  EXPECT_TRUE(call.has("error")) << call.toJson();
  server.unregisterAgent("own-only");
}

TEST_F(McpHttpFixture, ToolCallGateRunsBeforeDispatcherAndExpiresWithAgent) {
  int dispatched = 0;
  bool allow = false;
  server.setDispatcher([&](const std::function<void()> &execute) {
    ++dispatched;
    execute();
  });
  server.registerAgent("cli-agent",
                       {{},
                        [&](const std::string &name, const Json &args,
                            const std::function<Json()> &execute) {
                          EXPECT_EQ(name, "object_set");
                          EXPECT_EQ(args["value"], 99);
                          if (allow)
                            return execute();
                          return textResult("rejected", true);
                        }});
  PhHttpClient client(loopbackUrl(server.httpPort()));
  const Json message =
      request("tools/call",
              toolCall("object_set", Json::object({{"object", widget->id()},
                                                   {"property", "value"},
                                                   {"value", 99}})));
  const auto call = [&] {
    const auto response =
        client.post("/mcp", message.toJson(), "application/json",
                    {{PhMcpServer::kAgentHeader, "cli-agent"}});
    EXPECT_EQ(response.status, 200);
    return Json::fromJson(response.body);
  };
  EXPECT_TRUE(call()["result"]["isError"].asBool());
  EXPECT_EQ(dispatched, 0);
  EXPECT_EQ(widget->value, 0);
  allow = true;
  EXPECT_FALSE(call()["result"]["isError"].asBool());
  EXPECT_EQ(dispatched, 1);
  EXPECT_EQ(widget->value, 99);
  server.unregisterAgent("cli-agent");
  EXPECT_TRUE(call().has("error"));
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
    const Json reply = rpc(request("tools/list", Json::object(), 10));
    for (const auto &tool : reply["result"]["tools"].elements())
      out.push_back(tool["name"].asString());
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
    const Json reply =
        rpc(request("tools/call", toolCall(tool, arguments), 11));
    return reply["result"];
  };
  const Json set = call("object_set", Json::object({{"object", widget->id()},
                                                    {"property", "value"},
                                                    {"value", 99}}));
  EXPECT_TRUE(set["isError"].asBool()) << set.toJson();
  EXPECT_NE(set.toJson().find("not allowed"), std::string::npos)
      << set.toJson();
  EXPECT_EQ(widget->value, 5);
  const Json get =
      call("object_get",
           Json::object({{"object", widget->id()}, {"property", "value"}}));
  EXPECT_FALSE(get["isError"].asBool()) << get.toJson();

  const Json method =
      Json::object({{"object", widget->id()}, {"method", "poke"}});
  EXPECT_NE(call("object_call", method).toJson().find("not allowed"),
            std::string::npos);
  server.setAccess({true, false});
  EXPECT_EQ(call("object_call", method).toJson().find("not allowed"),
            std::string::npos);
}

// The runtime's endpoint never swaps the project under a running show, even
// where it lets a caller call methods; the editor's does.
TEST_F(McpHttpFixture, AnEndpointCanKeepTheProjectAsItIs) {
  const auto call = [&](const Json &arguments) {
    return rpc(request("tools/call", toolCall("object_call", arguments),
                       12))["result"]
        .toJson();
  };
  const Json close = Json::object({{"subsystem", "Engine"},
                                   {"method", "closeProject"},
                                   {"args", Json::array({"Refuse"})}});
  const Json look =
      Json::object({{"subsystem", "Engine"}, {"method", "projectTemplates"}});

  server.setAccess({true, false, false});
  EXPECT_NE(call(close).find("not allowed"), std::string::npos);
  EXPECT_EQ(call(look).find("not allowed"), std::string::npos);
  server.setAccess({true, false, true});
  EXPECT_EQ(call(close).find("not allowed"), std::string::npos);
}
