#include "PhMcpServer.hpp"
#include "PhJsonRpcPeer.hpp"
#include "PhMemoryTransport.hpp"
#include "PhMethodInfo.hpp"
#include "PhObject.hpp"
#include "PhPropertyInfo.hpp"
#include "PhToolCatalog.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include "PhVariant.hpp"
#include <gtest/gtest.h>
#include <memory>
#include <mutex>

using Json = PhJsonRpcPeer::Json;

namespace {

// A reflected, id-addressable object the MCP tools can introspect and drive.
class McpWidget : public PhObject {
public:
  int value = 0;
  int doubleValue() { return value * 2; }
};

void registerMcpWidget() {
  static std::once_flag once;
  std::call_once(once, [] {
    PhTypeInfo *type = PhTypeRegistry::registerType<McpWidget>("McpWidget");

    PhMethodInfo doubleValue;
    doubleValue.setName("doubleValue");
    doubleValue.setInvoke([](void *obj, PhVariant *, size_t) -> PhVariant {
      return PhVariant(static_cast<McpWidget *>(obj)->doubleValue());
    });
    type->addMethod(std::move(doubleValue));

    PhPropertyInfo value;
    value.setName("value");
    value.setGetter([](void *obj) {
      return PhVariant(static_cast<McpWidget *>(obj)->value);
    });
    value.setSetter([](void *obj, const PhVariant &v) {
      static_cast<McpWidget *>(obj)->value = v.toInt32();
    });
    type->addProperty(std::move(value));
  });
}

struct McpFixture : ::testing::Test {
  PhMcpServer server;
  std::unique_ptr<PhJsonRpcPeer> client;
  std::shared_ptr<McpWidget> widget;

  void SetUp() override {
    registerMcpWidget();
    server.initialize(); // installs reflection tools into the catalog
    auto [ts, tc] = PhMemoryTransport::createPair();
    server.serve(std::move(ts));
    client = std::make_unique<PhJsonRpcPeer>(std::move(tc));
    client->start();
    widget = std::make_shared<McpWidget>();
  }

  void TearDown() override {
    client.reset();
    server.stop();
  }
};

// tools/call returns the JSON-encoded handler result in its first text block.
Json toolResultJson(const Json &callResult) {
  return Json::parse(callResult["content"][0]["text"].get<std::string>());
}

} // namespace

TEST_F(McpFixture, Initialize) {
  auto res = client->call("initialize", {{"protocolVersion", "2025-06-18"},
                                         {"capabilities", Json::object()},
                                         {"clientInfo", {{"name", "test"}}}});
  ASSERT_TRUE(res.ok) << res.errorMessage;
  EXPECT_EQ(res.result["protocolVersion"], "2025-06-18");
  EXPECT_TRUE(res.result["capabilities"].contains("tools"));
  EXPECT_EQ(res.result["serverInfo"]["name"], "PhantomStudio");
}

TEST_F(McpFixture, ToolsListExposesReflectionTools) {
  auto res = client->call("tools/list", Json::object());
  ASSERT_TRUE(res.ok) << res.errorMessage;
  bool hasObjectGet = false;
  for (const auto &tool : res.result["tools"]) {
    EXPECT_TRUE(tool.contains("inputSchema"));
    if (tool["name"] == "object_get")
      hasObjectGet = true;
  }
  EXPECT_TRUE(hasObjectGet);
}

TEST_F(McpFixture, ToolsCallObjectSetAndGet) {
  auto setRes = client->call(
      "tools/call",
      {{"name", "object_set"},
       {"arguments",
        {{"object", widget->getId()}, {"property", "value"}, {"value", 21}}}});
  ASSERT_TRUE(setRes.ok) << setRes.errorMessage;
  EXPECT_FALSE(setRes.result["isError"].get<bool>());
  EXPECT_EQ(widget->value, 21);

  auto getRes = client->call(
      "tools/call",
      {{"name", "object_get"},
       {"arguments", {{"object", widget->getId()}, {"property", "value"}}}});
  ASSERT_TRUE(getRes.ok) << getRes.errorMessage;
  EXPECT_EQ(toolResultJson(getRes.result).get<int>(), 21);
}

TEST_F(McpFixture, ToolsCallObjectMethod) {
  widget->value = 5;
  auto res = client->call("tools/call", {{"name", "object_call"},
                                         {"arguments",
                                          {{"object", widget->getId()},
                                           {"method", "doubleValue"}}}});
  ASSERT_TRUE(res.ok) << res.errorMessage;
  EXPECT_EQ(toolResultJson(res.result).get<int>(), 10);
}

TEST_F(McpFixture, UnknownToolIsProtocolError) {
  auto res = client->call("tools/call",
                          {{"name", "nope"}, {"arguments", Json::object()}});
  EXPECT_FALSE(res.ok);
  EXPECT_EQ(res.errorCode, PhJsonRpcPeer::kMethodNotFound);
}

TEST_F(McpFixture, HandlerFailureIsInBandError) {
  auto res = client->call(
      "tools/call",
      {{"name", "object_get"},
       {"arguments", {{"object", "missing-id"}, {"property", "value"}}}});
  ASSERT_TRUE(res.ok) << res.errorMessage; // protocol-level success
  EXPECT_TRUE(res.result["isError"].get<bool>());
}
