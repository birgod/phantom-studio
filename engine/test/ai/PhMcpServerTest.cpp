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
#include <map>
#include <memory>
#include <mutex>
#include <string>

using Json = PhJsonRpcPeer::Json;

namespace {

PhParameterInfo parameter(std::string name, const std::type_info &type) {
  PhParameterInfo info;
  info.setName(std::move(name));
  info.setType(&type);
  info.addMetadata("source", "test");
  return info;
}

// A reflected, id-addressable object the MCP tools can introspect and drive.
class McpWidget : public PhObject {
public:
  int value = 0;
  std::string label;
  int doubleValue() { return value * 2; }
  std::string configure(const std::map<std::string, PhVariant> &values) {
    if (auto it = values.find("value"); it != values.end())
      value = it->second.toInt32();
    if (auto it = values.find("label"); it != values.end())
      label = it->second.toString();
    return label + ":" + std::to_string(value);
  }
};

void registerMcpWidget() {
  static std::once_flag once;
  std::call_once(once, [] {
    PhTypeInfo *type = PhTypeRegistry::registerType<McpWidget>("McpWidget");
    type->addMetadata("category", "Test");

    PhMethodInfo doubleValue;
    doubleValue.setName("doubleValue");
    doubleValue.setReturnType(&typeid(int));
    doubleValue.setInvoke([](void *obj, PhVariant *, size_t) -> PhVariant {
      return PhVariant(static_cast<McpWidget *>(obj)->doubleValue());
    });
    type->addMethod(std::move(doubleValue));

    PhMethodInfo configure;
    configure.setName("configure");
    configure.setReturnType(&typeid(std::string));
    configure.addMetadata("category", "Config");
    configure.setParameters(
        {parameter("values", typeid(std::map<std::string, PhVariant>))});
    configure.setInvoke([](void *obj, PhVariant *args, size_t) -> PhVariant {
      auto values = args[0].getAs<std::map<std::string, PhVariant>>();
      if (!values)
        return PhVariant();
      return PhVariant(static_cast<McpWidget *>(obj)->configure(*values));
    });
    type->addMethod(std::move(configure));

    PhPropertyInfo value;
    value.setName("value");
    value.setType(PhTypeRegistry::getType<int>());
    value.addMetadata("unit", "count");
    value.setGetter([](void *obj) {
      return PhVariant(static_cast<McpWidget *>(obj)->value);
    });
    value.setSetter([](void *obj, const PhVariant &v) {
      static_cast<McpWidget *>(obj)->value = v.toInt32();
    });
    type->addProperty(std::move(value));

    PhPropertyInfo label;
    label.setName("label");
    label.setType(PhTypeRegistry::getType<std::string>());
    label.setGetter([](void *obj) {
      return PhVariant(static_cast<McpWidget *>(obj)->label);
    });
    label.setSetter([](void *obj, const PhVariant &v) {
      static_cast<McpWidget *>(obj)->label = v.toString();
    });
    type->addProperty(std::move(label));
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

TEST_F(McpFixture, ToolsCallObjectSetManyAndGetMany) {
  auto setRes = client->call(
      "tools/call", {{"name", "object_set_many"},
                     {"arguments",
                      {{"object", widget->getId()},
                       {"values", {{"value", 34}, {"label", "Bulk Mcp"}}}}}});
  ASSERT_TRUE(setRes.ok) << setRes.errorMessage;
  EXPECT_FALSE(setRes.result["isError"].get<bool>());
  EXPECT_EQ(widget->value, 34);
  EXPECT_EQ(widget->label, "Bulk Mcp");

  auto getRes = client->call(
      "tools/call", {{"name", "object_get_many"},
                     {"arguments",
                      {{"object", widget->getId()},
                       {"properties", Json::array({"value", "label"})}}}});
  ASSERT_TRUE(getRes.ok) << getRes.errorMessage;
  Json result = toolResultJson(getRes.result);
  EXPECT_EQ(result["value"].get<int>(), 34);
  EXPECT_EQ(result["label"], "Bulk Mcp");

  auto allRes = client->call("tools/call",
                             {{"name", "object_get_many"},
                              {"arguments", {{"object", widget->getId()}}}});
  ASSERT_TRUE(allRes.ok) << allRes.errorMessage;
  Json all = toolResultJson(allRes.result);
  EXPECT_EQ(all["value"].get<int>(), 34);
  EXPECT_EQ(all["label"], "Bulk Mcp");
}

TEST_F(McpFixture, ToolsListExposesBulkReflectionTools) {
  auto res = client->call("tools/list", Json::object());
  ASSERT_TRUE(res.ok) << res.errorMessage;
  bool hasGetMany = false;
  bool hasSetMany = false;
  bool hasDescribeObject = false;
  for (const auto &tool : res.result["tools"]) {
    if (tool["name"] == "object_get_many")
      hasGetMany = true;
    if (tool["name"] == "object_set_many")
      hasSetMany = true;
    if (tool["name"] == "object_describe")
      hasDescribeObject = true;
  }
  EXPECT_TRUE(hasGetMany);
  EXPECT_TRUE(hasSetMany);
  EXPECT_TRUE(hasDescribeObject);
}

TEST_F(McpFixture, ToolsCallObjectDescribe) {
  widget->value = 19;
  widget->label = "described";
  auto res = client->call("tools/call",
                          {{"name", "object_describe"},
                           {"arguments", {{"object", widget->getId()}}}});
  ASSERT_TRUE(res.ok) << res.errorMessage;
  EXPECT_FALSE(res.result["isError"].get<bool>());
  Json result = toolResultJson(res.result);
  EXPECT_EQ(result["id"], widget->getId());
  EXPECT_EQ(result["type"], "McpWidget");
  EXPECT_EQ(result["typeMetadata"]["category"], "Test");
  EXPECT_TRUE(result["baseTypes"].is_array());

  bool hasValue = false;
  bool hasConfigure = false;
  for (const auto &property : result["properties"]) {
    if (property["name"] == "value") {
      hasValue = true;
      EXPECT_EQ(property["value"].get<int>(), 19);
      EXPECT_EQ(property["metadata"]["unit"], "count");
    }
  }
  for (const auto &method : result["methods"]) {
    if (method["name"] == "configure") {
      hasConfigure = true;
      EXPECT_EQ(method["metadata"]["category"], "Config");
      EXPECT_EQ(method["parameters"][0]["metadata"]["source"], "test");
    }
  }
  EXPECT_TRUE(hasValue);
  EXPECT_TRUE(hasConfigure);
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

TEST_F(McpFixture, ToolsCallObjectMethodWithJsonObjectArgument) {
  auto res = client->call(
      "tools/call",
      {{"name", "object_call"},
       {"arguments",
        {{"object", widget->getId()},
         {"method", "configure"},
         {"args", Json::array({{{"value", 7}, {"label", "mcp"}}})}}}});
  ASSERT_TRUE(res.ok) << res.errorMessage;
  EXPECT_FALSE(res.result["isError"].get<bool>());
  EXPECT_EQ(toolResultJson(res.result).get<std::string>(), "mcp:7");
  EXPECT_EQ(widget->value, 7);
  EXPECT_EQ(widget->label, "mcp");
}

TEST_F(McpFixture, ToolsCallObjectMethodWithKeywordArguments) {
  auto res = client->call(
      "tools/call",
      {{"name", "object_call"},
       {"arguments",
        {{"object", widget->getId()},
         {"method", "configure"},
         {"kwargs", {{"values", {{"value", 11}, {"label", "kw"}}}}}}}});
  ASSERT_TRUE(res.ok) << res.errorMessage;
  EXPECT_FALSE(res.result["isError"].get<bool>());
  EXPECT_EQ(toolResultJson(res.result).get<std::string>(), "kw:11");
  EXPECT_EQ(widget->value, 11);
  EXPECT_EQ(widget->label, "kw");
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
