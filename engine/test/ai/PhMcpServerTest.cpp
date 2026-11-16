#include "ai/PhMcpServer.hpp"

#include "ai/PhToolCatalog.hpp"
#include "core/PhObject.hpp"
#include "network/PhJsonRpcPeer.hpp"
#include "network/PhMemoryTransport.hpp"
#include "reflection/PhBaseClassInfo.hpp"
#include "reflection/PhMethodInfo.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"

#include <algorithm>
#include <map>
#include <memory>
#include <mutex>
#include <string>

#include <gtest/gtest.h>

using Json = PhJsonRpcPeer::Json;

namespace {

enum class McpWidgetMode { Auto = 0, Manual = 1 };

PhParameterInfo parameter(std::string name, const std::type_info &type) {
  PhParameterInfo info;
  info.setName(std::move(name));
  info.setTypeId(&type);
  info.addMetadata("source", "test");
  return info;
}

// A reflected, id-addressable object the MCP tools can introspect and drive.
class McpWidget : public PhObject {
public:
  int value = 0;
  int mode = 0;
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
    PhEnum<McpWidgetMode>("McpWidgetMode")
        .value("Auto", McpWidgetMode::Auto)
        .value("Manual", McpWidgetMode::Manual);

    PhTypeInfo *type = PhTypeRegistry::registerType<McpWidget>("McpWidget");
    type->addMetadata("category", "Test");
    PhTypeInfo *objectType = PhTypeRegistry::getType<PhObject>();
    ASSERT_NE(objectType, nullptr);
    PhTypeRegistry::registerInheritance(type, objectType);
    PhBaseClassInfo baseInfo;
    baseInfo.setType(objectType);
    baseInfo.setCastFunction([](void *derived) -> void * {
      return static_cast<PhObject *>(static_cast<McpWidget *>(derived));
    });
    type->addBaseClass(std::move(baseInfo));

    PhMethodInfo doubleValue;
    doubleValue.setName("doubleValue");
    doubleValue.setReturnTypeId(&typeid(int));
    doubleValue.setInvoke([](void *obj, PhVariant *, size_t) -> PhVariant {
      return PhVariant(static_cast<McpWidget *>(obj)->doubleValue());
    });
    type->addMethod(std::move(doubleValue));

    PhMethodInfo configure;
    configure.setName("configure");
    configure.setReturnTypeId(&typeid(std::string));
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

    PhPropertyInfo mode;
    mode.setName("mode");
    mode.setType(PhTypeRegistry::getType<int>());
    mode.addMetadata("enum", "McpWidgetMode");
    mode.setGetter([](void *obj) {
      return PhVariant(static_cast<McpWidget *>(obj)->mode);
    });
    mode.setSetter([](void *obj, const PhVariant &v) {
      static_cast<McpWidget *>(obj)->mode = v.toInt32();
    });
    type->addProperty(std::move(mode));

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
  bool hasListTypes = false;
  bool hasObjectGet = false;
  bool hasListEnums = false;
  bool hasDescribeEnum = false;
  for (const auto &tool : res.result["tools"]) {
    EXPECT_TRUE(tool.contains("inputSchema"));
    if (tool["name"] == "engine_list_types") {
      hasListTypes = true;
      EXPECT_TRUE(tool["inputSchema"]["properties"].contains("base"));
      EXPECT_TRUE(
          tool["inputSchema"]["properties"].contains("constructibleOnly"));
    }
    if (tool["name"] == "object_get")
      hasObjectGet = true;
    if (tool["name"] == "engine_list_enums")
      hasListEnums = true;
    if (tool["name"] == "engine_describe_enum")
      hasDescribeEnum = true;
  }
  EXPECT_TRUE(hasListTypes);
  EXPECT_TRUE(hasObjectGet);
  EXPECT_TRUE(hasListEnums);
  EXPECT_TRUE(hasDescribeEnum);
}

TEST_F(McpFixture, ToolsCallListTypesFilters) {
  auto res =
      client->call("tools/call", {{"name", "engine_list_types"},
                                  {"arguments", {{"includeEnums", false}}}});
  ASSERT_TRUE(res.ok) << res.errorMessage;
  EXPECT_FALSE(res.result["isError"].get<bool>());
  Json names = toolResultJson(res.result);
  EXPECT_NE(std::find(names.begin(), names.end(), Json("McpWidget")),
            names.end());
  EXPECT_EQ(std::find(names.begin(), names.end(), Json("McpWidgetMode")),
            names.end());

  auto constructible = client->call(
      "tools/call", {{"name", "engine_list_types"},
                     {"arguments", {{"constructibleOnly", true}}}});
  ASSERT_TRUE(constructible.ok) << constructible.errorMessage;
  EXPECT_FALSE(constructible.result["isError"].get<bool>());
  Json constructibleNames = toolResultJson(constructible.result);
  EXPECT_EQ(std::find(constructibleNames.begin(), constructibleNames.end(),
                      Json("McpWidget")),
            constructibleNames.end());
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

  auto setEnumRes = client->call("tools/call", {{"name", "object_set"},
                                                {"arguments",
                                                 {{"object", widget->getId()},
                                                  {"property", "mode"},
                                                  {"value", "Manual"}}}});
  ASSERT_TRUE(setEnumRes.ok) << setEnumRes.errorMessage;
  EXPECT_FALSE(setEnumRes.result["isError"].get<bool>());
  EXPECT_EQ(widget->mode, static_cast<int>(McpWidgetMode::Manual));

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
  bool hasMode = false;
  bool hasConfigure = false;
  bool hasPropertyChanged = false;
  for (const auto &property : result["properties"]) {
    if (property["name"] == "value") {
      hasValue = true;
      EXPECT_EQ(property["value"].get<int>(), 19);
      EXPECT_EQ(property["metadata"]["unit"], "count");
    }
    if (property["name"] == "mode") {
      hasMode = true;
      EXPECT_EQ(property["enumName"], "McpWidgetMode");
      EXPECT_EQ(property["enumValues"]["Manual"],
                static_cast<int>(McpWidgetMode::Manual));
    }
  }
  for (const auto &method : result["methods"]) {
    if (method["name"] == "configure") {
      hasConfigure = true;
      EXPECT_EQ(method["metadata"]["category"], "Config");
      EXPECT_EQ(method["parameters"][0]["metadata"]["source"], "test");
    }
  }
  for (const auto &signal : result["signals"]) {
    if (signal["name"] == "propertyChanged") {
      hasPropertyChanged = true;
      EXPECT_EQ(signal["eventType"], "PropertyChangeEvent");
    }
  }
  EXPECT_TRUE(hasValue);
  EXPECT_TRUE(hasMode);
  EXPECT_TRUE(hasConfigure);
  EXPECT_TRUE(hasPropertyChanged);
}

TEST_F(McpFixture, ToolsCallEnumCatalog) {
  auto listRes = client->call("tools/call", {{"name", "engine_list_enums"},
                                             {"arguments", Json::object()}});
  ASSERT_TRUE(listRes.ok) << listRes.errorMessage;
  EXPECT_FALSE(listRes.result["isError"].get<bool>());
  Json names = toolResultJson(listRes.result);
  bool found = false;
  for (const auto &name : names) {
    if (name == "McpWidgetMode")
      found = true;
  }
  EXPECT_TRUE(found);

  auto describeRes =
      client->call("tools/call", {{"name", "engine_describe_enum"},
                                  {"arguments", {{"enum", "McpWidgetMode"}}}});
  ASSERT_TRUE(describeRes.ok) << describeRes.errorMessage;
  EXPECT_FALSE(describeRes.result["isError"].get<bool>());
  Json description = toolResultJson(describeRes.result);
  EXPECT_EQ(description["values"]["Manual"],
            static_cast<int>(McpWidgetMode::Manual));
  ASSERT_TRUE(description["valueList"].is_array());
}

// Constants and free functions are only reachable through modules, so an agent
// that cannot see them cannot use any of the engine's non-member API.
TEST_F(McpFixture, ToolsCallModuleCatalog) {
  auto listRes = client->call("tools/call", {{"name", "engine_list_modules"},
                                             {"arguments", Json::object()}});
  ASSERT_TRUE(listRes.ok) << listRes.errorMessage;
  EXPECT_FALSE(listRes.result["isError"].get<bool>());
  Json names = toolResultJson(listRes.result);
  bool foundMath = false;
  for (const auto &name : names)
    foundMath = foundMath || name == "Math";
  EXPECT_TRUE(foundMath);

  auto describeRes =
      client->call("tools/call", {{"name", "engine_describe_module"},
                                  {"arguments", {{"module", "Math"}}}});
  ASSERT_TRUE(describeRes.ok) << describeRes.errorMessage;
  EXPECT_FALSE(describeRes.result["isError"].get<bool>());
  Json description = toolResultJson(describeRes.result);
  EXPECT_EQ(description["name"], "Math");
  EXPECT_FALSE(description["constants"].empty());
  EXPECT_FALSE(description["functions"].empty());
}

TEST_F(McpFixture, ToolsCallModuleConstantAndFunction) {
  auto constantRes = client->call(
      "tools/call", {{"name", "engine_get_constant"},
                     {"arguments", {{"module", "Math"}, {"name", "PI"}}}});
  ASSERT_TRUE(constantRes.ok) << constantRes.errorMessage;
  EXPECT_FALSE(constantRes.result["isError"].get<bool>());
  Json constant = toolResultJson(constantRes.result);
  EXPECT_EQ(constant["name"], "PI");
  EXPECT_NEAR(constant["value"].get<double>(), 3.14159265358979, 1e-12);

  auto callRes = client->call("tools/call", {{"name", "engine_call_function"},
                                             {"arguments",
                                              {{"module", "Math"},
                                               {"function", "rad2deg"},
                                               {"args", {3.14159265358979}}}}});
  ASSERT_TRUE(callRes.ok) << callRes.errorMessage;
  EXPECT_FALSE(callRes.result["isError"].get<bool>());
  EXPECT_NEAR(toolResultJson(callRes.result).get<double>(), 180.0, 1e-9);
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
