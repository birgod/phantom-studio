#include "network/PhReflectionRpc.hpp"

#include "animation/PhTimeline.hpp"
#include "core/PhImage.hpp"
#include "core/PhObject.hpp"
#include "graph/nodes/text/PhLookupNode.hpp"
#include "network/PhJsonRpcPeer.hpp"
#include "network/PhMemoryTransport.hpp"
#include "reflection/PhBaseClassInfo.hpp"
#include "reflection/PhMethodInfo.hpp"
#include "reflection/PhParameterInfo.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhReflection.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"
#include "reflection/PhVariant.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/3d/PhPbrMaterial3dResource.hpp"
#include "resource/script/PhScriptResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMeshRendererComponent3d.hpp"
#include "scene/3d/components/PhTimelineComponent3d.hpp"

#include <algorithm>
#include <cmath>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

#include <gtest/gtest.h>

using Json = PhReflectionRpc::Json;

namespace {

enum class RpcCalcMode { Auto = 0, Manual = 1 };

PhParameterInfo parameter(std::string name, const std::type_info &type) {
  PhParameterInfo info;
  info.setName(std::move(name));
  info.setTypeId(&type);
  info.setMetadata("source", "test");
  return info;
}

// A reflected test object addressable via PhObjectRegistry by id.
class RpcCalc : public PhObject {
public:
  int sum = 0;
  int mode = 0;
  std::string label;
  int add(int a, int b) {
    sum = a + b;
    return sum;
  }
  std::string tag(int v) { return "int:" + std::to_string(v); }
  std::string tag(const std::string &v) { return "string:" + v; }
  std::string configure(const std::map<std::string, PhVariant> &values) {
    if (auto it = values.find("sum"); it != values.end())
      sum = it->second.toInt32();
    if (auto it = values.find("label"); it != values.end())
      label = it->second.toString();
    return label + ":" + std::to_string(sum);
  }
};

void registerRpcCalc() {
  static std::once_flag once;
  std::call_once(once, [] {
    PhEnum<RpcCalcMode>("RpcCalcMode")
        .value("Auto", RpcCalcMode::Auto)
        .value("Manual", RpcCalcMode::Manual);

    PhTypeInfo *type = PhTypeRegistry::registerType<RpcCalc>("RpcCalc");
    type->setMeta(PhMeta::Category, "Test");
    PhTypeInfo *objectType = PhTypeRegistry::getType<PhObject>();
    ASSERT_NE(objectType, nullptr);
    PhTypeRegistry::registerInheritance(
        type,
        {objectType, [](void *derived) -> void * {
           return static_cast<PhObject *>(static_cast<RpcCalc *>(derived));
         }});

    PhMethodInfo add;
    add.setName("add");
    add.setReturnTypeId(&typeid(int));
    add.setParameters(
        {parameter("a", typeid(int)), parameter("b", typeid(int))});
    add.setInvoke([](void *obj, PhVariant *args, size_t) -> PhVariant {
      auto *c = static_cast<RpcCalc *>(obj);
      return PhVariant(c->add(args[0].toInt32(), args[1].toInt32()));
    });
    type->addMethod(std::move(add));

    PhMethodInfo configure;
    configure.setName("configure");
    configure.setReturnTypeId(&typeid(std::string));
    configure.setMeta(PhMeta::Category, "Config");
    configure.setParameters(
        {parameter("values", typeid(std::map<std::string, PhVariant>))});
    configure.setInvoke([](void *obj, PhVariant *args, size_t) -> PhVariant {
      auto values = args[0].getAs<std::map<std::string, PhVariant>>();
      if (!values)
        return PhVariant();
      return PhVariant(static_cast<RpcCalc *>(obj)->configure(*values));
    });
    type->addMethod(std::move(configure));

    // Two overloads under one name, so the RPC layer has to pick by arguments.
    PhMethodInfo tagInt;
    tagInt.setName("tag");
    tagInt.setReturnTypeId(&typeid(std::string));
    tagInt.setParameters({parameter("value", typeid(int))});
    tagInt.setInvoke([](void *obj, PhVariant *args, size_t) -> PhVariant {
      return PhVariant(static_cast<RpcCalc *>(obj)->tag(args[0].toInt32()));
    });
    type->addMethod(std::move(tagInt));

    PhMethodInfo tagText;
    tagText.setName("tag");
    tagText.setReturnTypeId(&typeid(std::string));
    tagText.setParameters({parameter("text", typeid(std::string))});
    tagText.setInvoke([](void *obj, PhVariant *args, size_t) -> PhVariant {
      return PhVariant(static_cast<RpcCalc *>(obj)->tag(args[0].toString()));
    });
    type->addMethod(std::move(tagText));

    // An enum handed back the way the builder hands every enum back.
    PhMethodInfo getMode;
    getMode.setName("getMode");
    getMode.setReturnTypeId(&typeid(RpcCalcMode));
    getMode.setInvoke([](void *obj, PhVariant *, size_t) -> PhVariant {
      return PhReflectionDetail::resultToVariant(
          static_cast<RpcCalcMode>(static_cast<RpcCalc *>(obj)->mode));
    });
    type->addMethod(std::move(getMode));

    PhPropertyInfo sum;
    sum.setName("sum");
    sum.setType(PhTypeRegistry::getType<int>());
    sum.setMeta(PhMeta::Unit, "count");
    sum.setGetter(
        [](void *obj) { return PhVariant(static_cast<RpcCalc *>(obj)->sum); });
    sum.setSetter([](void *obj, const PhVariant &v) {
      static_cast<RpcCalc *>(obj)->sum = v.toInt32();
      return true;
    });
    type->addProperty(std::move(sum));

    PhPropertyInfo mode;
    mode.setName("mode");
    mode.setType(PhTypeRegistry::getType<RpcCalcMode>());
    mode.setGetter(
        [](void *obj) { return PhVariant(static_cast<RpcCalc *>(obj)->mode); });
    mode.setSetter([](void *obj, const PhVariant &v) {
      static_cast<RpcCalc *>(obj)->mode = v.toInt32();
      return true;
    });
    type->addProperty(std::move(mode));

    PhPropertyInfo label;
    label.setName("label");
    label.setType(PhTypeRegistry::getType<std::string>());
    label.setGetter([](void *obj) {
      return PhVariant(static_cast<RpcCalc *>(obj)->label);
    });
    label.setSetter([](void *obj, const PhVariant &v) {
      static_cast<RpcCalc *>(obj)->label = v.toString();
      return true;
    });
    type->addProperty(std::move(label));
  });
}

struct RpcFixture : ::testing::Test {
  std::unique_ptr<PhJsonRpcPeer> server;
  std::unique_ptr<PhJsonRpcPeer> client;
  std::shared_ptr<RpcCalc> object;

  void SetUp() override {
    registerRpcCalc();
    auto [ts, tc] = PhMemoryTransport::createPair();
    server = std::make_unique<PhJsonRpcPeer>(std::move(ts));
    client = std::make_unique<PhJsonRpcPeer>(std::move(tc));
    PhReflectionRpc::install(*server);
    server->start();
    client->start();
    object = std::make_shared<RpcCalc>();
  }
};

} // namespace

TEST_F(RpcFixture, CallMethod) {
  Json params = Json::object({{"object", object->id()},
                              {"method", "add"},
                              {"args", Json::array({2, 3})}});
  auto res = client->call("reflect.call", params);
  ASSERT_TRUE(res.ok) << res.errorMessage;
  EXPECT_EQ(res.result.as<int>(), 5);
}

// An enum a method returns comes back by name, as an enum property does --
// not as an object no client can read.
TEST_F(RpcFixture, AnEnumAMethodReturnsComesBackByName) {
  object->mode = static_cast<int>(RpcCalcMode::Manual);
  auto res = client->call(
      "reflect.call",
      Json::object({{"object", object->id()}, {"method", "getMode"}}));
  ASSERT_TRUE(res.ok) << res.errorMessage;
  EXPECT_EQ(res.result, "Manual");
}

TEST_F(RpcFixture, CallMethodWithKeywordArguments) {
  Json params = Json::object({{"object", object->id()},
                              {"method", "add"},
                              {"kwargs", Json::object({{"b", 6}, {"a", 4}})}});
  auto res = client->call("reflect.call", params);
  ASSERT_TRUE(res.ok) << res.errorMessage;
  EXPECT_EQ(res.result.as<int>(), 10);
}

TEST_F(RpcFixture, CallMethodWithJsonObjectArgument) {
  Json params = Json::object(
      {{"object", object->id()},
       {"method", "configure"},
       {"args", Json::array({Json::object({{"sum", 9}, {"label", "rpc"}})})}});
  auto res = client->call("reflect.call", params);
  ASSERT_TRUE(res.ok) << res.errorMessage;
  EXPECT_EQ(res.result.asString(), "rpc:9");
  EXPECT_EQ(object->sum, 9);
  EXPECT_EQ(object->label, "rpc");
}

TEST_F(RpcFixture, JsonVariantRoundTripSupportsContainers) {
  Json source = Json::object({{"name", "node"},
                              {"enabled", true},
                              {"values", Json::array({1, "two", false})},
                              {"nested", Json::object({{"x", 1.5}})}});
  PhVariant variant = PhReflectionRpc::fromJson(source);
  const Json roundTrip = PhReflectionRpc::toJson(variant);
  EXPECT_EQ(roundTrip["name"], "node");
  EXPECT_EQ(roundTrip["enabled"], true);
  ASSERT_TRUE(roundTrip["values"].isArray());
  EXPECT_EQ(roundTrip["values"][0].as<int>(), 1);
  EXPECT_EQ(roundTrip["values"][1], "two");
  EXPECT_EQ(roundTrip["values"][2], false);
  EXPECT_EQ(roundTrip["nested"]["x"].asDouble(), 1.5);
}

TEST_F(RpcFixture, GetProperty) {
  object->sum = 17;
  auto res = client->call("reflect.get", Json::object({{"object", object->id()},
                                                       {"property", "sum"}}));
  ASSERT_TRUE(res.ok) << res.errorMessage;
  EXPECT_EQ(res.result.as<int>(), 17);
}

TEST_F(RpcFixture, SetProperty) {
  auto res = client->call("reflect.set", Json::object({{"object", object->id()},
                                                       {"property", "sum"},
                                                       {"value", 42}}));
  ASSERT_TRUE(res.ok) << res.errorMessage;
  EXPECT_EQ(object->sum, 42);

  auto enumRes =
      client->call("reflect.set", Json::object({{"object", object->id()},
                                                {"property", "mode"},
                                                {"value", "Manual"}}));
  ASSERT_TRUE(enumRes.ok) << enumRes.errorMessage;
  EXPECT_EQ(object->mode, static_cast<int>(RpcCalcMode::Manual));
}

// A value left out is refused as bad params, not taken as null.
TEST_F(RpcFixture, SetPropertyWithoutAValueIsRefused) {
  auto res = client->call("reflect.set", Json::object({{"object", object->id()},
                                                       {"property", "sum"}}));
  EXPECT_FALSE(res.ok);
  EXPECT_EQ(res.errorCode, PhJsonRpcPeer::kInvalidParams);
}

// What the property cannot hold is an error that says so, and nothing is
// written: an agent that is told "true" goes on as if it had been.
TEST_F(RpcFixture, AValueThePropertyCannotHoldIsRefused) {
  object->sum = 17;
  object->mode = static_cast<int>(RpcCalcMode::Manual);
  const auto refusal = [&](const char *property, Json value) {
    const auto res = client->call("reflect.set",
                                  Json::object({{"object", object->id()},
                                                {"property", property},
                                                {"value", std::move(value)}}));
    EXPECT_FALSE(res.ok) << property;
    return res.errorMessage;
  };
  EXPECT_NE(refusal("sum", nullptr).find("expected int, got null"),
            std::string::npos);
  EXPECT_NE(refusal("sum", "many").find("expected int, got string"),
            std::string::npos);
  EXPECT_NE(refusal("sum", Json::object({{"x", 1}})).find("got a map"),
            std::string::npos);
  // With the names it could have been.
  EXPECT_NE(refusal("mode", "Sideways").find("Manual"), std::string::npos);
  EXPECT_EQ(object->sum, 17);
  EXPECT_EQ(object->mode, static_cast<int>(RpcCalcMode::Manual));
}

// A name that is not text is bad params; nlohmann threw on it, and the peer
// answered with an internal error.
TEST_F(RpcFixture, ANameThatIsNotTextIsBadParams) {
  auto res = client->call(
      "reflect.get", Json::object({{"object", object->id()}, {"property", 5}}));
  EXPECT_FALSE(res.ok);
  EXPECT_EQ(res.errorCode, PhJsonRpcPeer::kInvalidParams);
}

TEST_F(RpcFixture, GetAndSetManyProperties) {
  auto setRes = client->call(
      "reflect.setMany",
      Json::object(
          {{"object", object->id()},
           {"values", Json::object({{"sum", 31}, {"label", "Bulk Rpc"}})}}));
  ASSERT_TRUE(setRes.ok) << setRes.errorMessage;
  EXPECT_TRUE(setRes.result.asBool());
  EXPECT_EQ(object->sum, 31);
  EXPECT_EQ(object->label, "Bulk Rpc");

  auto getRes = client->call(
      "reflect.getMany",
      Json::object({{"object", object->id()},
                    {"properties", Json::array({"sum", "label"})}}));
  ASSERT_TRUE(getRes.ok) << getRes.errorMessage;
  EXPECT_EQ(getRes.result["sum"].as<int>(), 31);
  EXPECT_EQ(getRes.result["label"], "Bulk Rpc");

  auto allRes =
      client->call("reflect.getMany", Json::object({{"object", object->id()}}));
  ASSERT_TRUE(allRes.ok) << allRes.errorMessage;
  EXPECT_EQ(allRes.result["sum"].as<int>(), 31);
  EXPECT_EQ(allRes.result["label"], "Bulk Rpc");
}

TEST_F(RpcFixture, ObjectNotFound) {
  auto res = client->call("reflect.call",
                          Json::object({{"object", "does-not-exist"},
                                        {"method", "add"},
                                        {"args", Json::array({1, 2})}}));
  EXPECT_FALSE(res.ok);
  EXPECT_EQ(res.errorCode, PhJsonRpcPeer::kInvalidParams);
}

// Constants and free functions belong to no type, so they are only reachable
// over RPC through the module surface.
// Methods sharing a name form an overload set; the call must reach the one
// whose parameters fit, not simply the first declared.
TEST_F(RpcFixture, CallsResolveOverloads) {
  auto intRes =
      client->call("reflect.call", Json::object({{"object", object->id()},
                                                 {"method", "tag"},
                                                 {"args", Json::array({5})}}));
  ASSERT_TRUE(intRes.ok) << intRes.errorMessage;
  EXPECT_EQ(intRes.result.asString(), "int:5");

  auto textRes = client->call("reflect.call",
                              Json::object({{"object", object->id()},
                                            {"method", "tag"},
                                            {"args", Json::array({"hello"})}}));
  ASSERT_TRUE(textRes.ok) << textRes.errorMessage;
  EXPECT_EQ(textRes.result.asString(), "string:hello");
}

TEST_F(RpcFixture, ListsAndDescribesModules) {
  auto listed = client->call("reflect.listModules", {});
  ASSERT_TRUE(listed.ok) << listed.errorMessage;
  ASSERT_TRUE(listed.result.isArray());
  bool hasMath = false;
  for (const auto &name : listed.result.elements())
    hasMath = hasMath || name == "Math";
  EXPECT_TRUE(hasMath);

  auto described = client->call("reflect.describeModule",
                                Json::object({{"module", "Math"}}));
  ASSERT_TRUE(described.ok) << described.errorMessage;
  const Json &module = described.result;
  EXPECT_EQ(module["name"], "Math");
  EXPECT_TRUE(module["constants"].isArray());
  EXPECT_FALSE(module["constants"].empty());
  EXPECT_TRUE(module["functions"].isArray());
  EXPECT_FALSE(module["functions"].empty());
}

TEST_F(RpcFixture, GetsModuleConstant) {
  auto res = client->call("reflect.getConstant",
                          Json::object({{"module", "Math"}, {"name", "PI"}}));
  ASSERT_TRUE(res.ok) << res.errorMessage;
  EXPECT_EQ(res.result["name"], "PI");
  EXPECT_NEAR(res.result["value"].asDouble(), 3.14159265358979, 1e-12);
}

TEST_F(RpcFixture, CallsModuleFunction) {
  auto res =
      client->call("reflect.callFunction",
                   Json::object({{"module", "Math"},
                                 {"function", "rad2deg"},
                                 {"args", Json::array({3.14159265358979})}}));
  ASSERT_TRUE(res.ok) << res.errorMessage;
  EXPECT_NEAR(res.result.asDouble(), 180.0, 1e-9);
}

TEST_F(RpcFixture, UnknownModuleFails) {
  auto res = client->call("reflect.describeModule",
                          Json::object({{"module", "Nope"}}));
  EXPECT_FALSE(res.ok);
}

TEST_F(RpcFixture, Describe) {
  auto res =
      client->call("reflect.describe", Json::object({{"type", "RpcCalc"}}));
  ASSERT_TRUE(res.ok) << res.errorMessage;
  const Json &type = res.result;
  EXPECT_EQ(type["name"], "RpcCalc");
  EXPECT_TRUE(type["baseTypes"].isArray());
  EXPECT_EQ(type["metadata"]["category"], "Test");
  EXPECT_FALSE(type["abstract"].asBool());
  EXPECT_FALSE(type["singleton"].asBool());

  bool hasAdd = false;
  bool hasConfigure = false;
  bool hasSum = false;
  bool hasMode = false;
  bool hasPropertyChanged = false;
  for (const auto &m : type["methods"].elements()) {
    if (m["name"] == "add") {
      hasAdd = true;
      EXPECT_EQ(m["params"].as<int>(), 2);
      ASSERT_EQ(m["parameters"].size(), 2);
      EXPECT_EQ(m["parameters"][0]["type"], "int");
      EXPECT_EQ(m["parameters"][1]["type"], "int");
      EXPECT_EQ(m["parameters"][0]["metadata"]["source"], "test");
    }
    if (m["name"] == "configure") {
      hasConfigure = true;
      EXPECT_EQ(m["metadata"]["category"], "Config");
    }
  }
  for (const auto &property : type["properties"].elements()) {
    if (property["name"] == "sum") {
      hasSum = true;
      EXPECT_TRUE(property.has("type"));
      EXPECT_EQ(property["metadata"]["unit"], "count");
    }
    if (property["name"] == "mode") {
      hasMode = true;
      EXPECT_EQ(property["enumName"], "RpcCalcMode");
      EXPECT_EQ(property["enumValues"]["Manual"],
                static_cast<int>(RpcCalcMode::Manual));
      ASSERT_TRUE(property["enumValueList"].isArray());
    }
  }
  for (const auto &signal : type["allSignals"].elements()) {
    if (signal["name"] == "propertyChanged") {
      hasPropertyChanged = true;
      EXPECT_EQ(signal["declaringType"], "Object");
      EXPECT_EQ(signal["eventType"], "PropertyChangeEvent");
    }
  }
  EXPECT_TRUE(hasAdd);
  EXPECT_TRUE(hasConfigure);
  EXPECT_TRUE(hasSum);
  EXPECT_TRUE(hasMode);
  EXPECT_TRUE(hasPropertyChanged);
}

// A script class's method takes values of no C++ type. Describing one read
// the type of each parameter through a null type_info and crashed the editor
// (MCP's engine_describe_type on a C# class); this catches it coming back.
TEST_F(RpcFixture, DescribesAMethodWhoseParametersHaveNoCppType) {
  PhTypeInfo *type = PhTypeRegistry::registerDynamicType(
      "RpcScripted", PhTypeRegistry::getType<PhObject>());
  ASSERT_NE(type, nullptr);
  PhMethodInfo method;
  method.setName("Advance");
  std::vector<PhParameterInfo> parameters(1);
  parameters[0].setName("arg0");
  method.setParameters(std::move(parameters));
  type->addMethod(std::move(method));

  auto res =
      client->call("reflect.describe", Json::object({{"type", "RpcScripted"}}));
  EXPECT_TRUE(res.ok) << res.errorMessage;
  EXPECT_TRUE(PhTypeRegistry::unregisterDynamicType("RpcScripted"));
}

// A script's reference is kept as an id, and is still a reference to whoever
// reads it.
TEST_F(RpcFixture, AReferenceKeptAsAnIdReadsAsOne) {
  PhPropertyInfo property;
  property.setName("target");
  property.setType(PhTypeRegistry::getType<PhObject>());
  property.setReference(true);
  std::string id = "A1B2";
  property.setGetter([&id](void *) { return PhVariant(id); });
  EXPECT_EQ(PhReflectionRpc::toJson(property, object.get()),
            Json::object({{"$ref", "A1B2"}}));
  id.clear();
  EXPECT_EQ(PhReflectionRpc::toJson(property, object.get()), Json(nullptr));
}

TEST_F(RpcFixture, DescribeObject) {
  object->sum = 12;
  object->mode = static_cast<int>(RpcCalcMode::Manual);
  object->label = "described";
  auto res = client->call("reflect.describeObject",
                          Json::object({{"object", object->id()}}));
  ASSERT_TRUE(res.ok) << res.errorMessage;
  const Json &described = res.result;
  EXPECT_EQ(described["id"], object->id());
  EXPECT_EQ(described["type"], "RpcCalc");
  EXPECT_EQ(described["typeMetadata"]["category"], "Test");
  EXPECT_TRUE(described["baseTypes"].isArray());

  bool hasSum = false;
  bool hasMode = false;
  bool hasAdd = false;
  bool hasConfigure = false;
  bool hasPropertyChanged = false;
  for (const auto &property : described["properties"].elements()) {
    if (property["name"] == "sum") {
      hasSum = true;
      EXPECT_EQ(property["value"].as<int>(), 12);
      EXPECT_FALSE(property["readOnly"].asBool());
      EXPECT_EQ(property["metadata"]["unit"], "count");
    }
    if (property["name"] == "mode") {
      hasMode = true;
      // Read by name, the way it is written.
      EXPECT_EQ(property["value"], "Manual");
      EXPECT_EQ(property["enumName"], "RpcCalcMode");
      EXPECT_EQ(property["enumValues"]["Auto"],
                static_cast<int>(RpcCalcMode::Auto));
    }
  }
  for (const auto &method : described["methods"].elements()) {
    if (method["name"] == "add") {
      hasAdd = true;
      EXPECT_EQ(method["params"].as<int>(), 2);
    }
    if (method["name"] == "configure") {
      hasConfigure = true;
      EXPECT_EQ(method["metadata"]["category"], "Config");
      EXPECT_EQ(method["parameters"][0]["metadata"]["source"], "test");
    }
  }
  for (const auto &signal : described["signals"].elements()) {
    if (signal["name"] == "propertyChanged") {
      hasPropertyChanged = true;
      EXPECT_EQ(signal["eventType"], "PropertyChangeEvent");
    }
  }
  EXPECT_TRUE(hasSum);
  EXPECT_TRUE(hasMode);
  EXPECT_TRUE(hasAdd);
  EXPECT_TRUE(hasConfigure);
  EXPECT_TRUE(hasPropertyChanged);
}

TEST_F(RpcFixture, ListTypesIncludesRegistered) {
  auto contains = [](const Json &list, const char *name) {
    const auto &names = list.elements();
    return std::find(names.begin(), names.end(), Json(name)) != names.end();
  };
  auto res = client->call("reflect.listTypes", {});
  ASSERT_TRUE(res.ok) << res.errorMessage;
  EXPECT_TRUE(contains(res.result, "RpcCalc"));

  auto noEnums = client->call("reflect.listTypes",
                              Json::object({{"includeEnums", false}}));
  ASSERT_TRUE(noEnums.ok) << noEnums.errorMessage;
  EXPECT_FALSE(contains(noEnums.result, "RpcCalcMode"));

  auto constructibleOnly = client->call(
      "reflect.listTypes", Json::object({{"constructibleOnly", true}}));
  ASSERT_TRUE(constructibleOnly.ok) << constructibleOnly.errorMessage;
  EXPECT_FALSE(contains(constructibleOnly.result, "RpcCalc"));

  auto missingBase = client->call("reflect.listTypes",
                                  Json::object({{"base", "__missing_type__"}}));
  EXPECT_FALSE(missingBase.ok);
  EXPECT_NE(missingBase.errorMessage.find("unknown base type"),
            std::string::npos);
}

TEST_F(RpcFixture, ListAndDescribeEnums) {
  auto listRes = client->call("reflect.listEnums", {});
  ASSERT_TRUE(listRes.ok) << listRes.errorMessage;
  bool found = false;
  for (const auto &name : listRes.result.elements()) {
    if (name == "RpcCalcMode")
      found = true;
  }
  EXPECT_TRUE(found);

  auto describeRes = client->call("reflect.describeEnum",
                                  Json::object({{"enum", "RpcCalcMode"}}));
  ASSERT_TRUE(describeRes.ok) << describeRes.errorMessage;
  EXPECT_EQ(describeRes.result["name"], "RpcCalcMode");
  EXPECT_EQ(describeRes.result["values"]["Manual"],
            static_cast<int>(RpcCalcMode::Manual));
  ASSERT_TRUE(describeRes.result["valueList"].isArray());
}

// Value types travel as objects of their fields, both ways, and a write names
// only the fields it changes.
TEST(PhReflectionRpcValueTypes, ReadAndWriteVectorAndQuaternionFields) {
  auto node = std::make_shared<PhNode3d>();
  const std::string id = node->id();
  auto set = [&id](const char *property, Json value) {
    return PhReflectionRpc::setProperty(Json::object(
        {{"object", id}, {"property", property}, {"value", std::move(value)}}));
  };
  auto get = [&id](const char *property) {
    return PhReflectionRpc::getProperty(
        Json::object({{"object", id}, {"property", property}}));
  };

  set("position", Json::object({{"x", 1.0}, {"y", 2.0}, {"z", 3.0}}));
  set("position", Json::object({{"y", 5.0}}));
  const Json position = get("position");
  EXPECT_DOUBLE_EQ(position["x"].asDouble(), 1.0);
  EXPECT_DOUBLE_EQ(position["y"].asDouble(), 5.0);
  EXPECT_DOUBLE_EQ(position["z"].asDouble(), 3.0);

  // Real part named, so field order cannot silently build another rotation.
  const double s = std::sqrt(0.5);
  set("rotation", Json::object({{"w", s}, {"x", 0.0}, {"y", s}, {"z", 0.0}}));
  const Json rotation = get("rotation");
  EXPECT_NEAR(rotation["w"].asDouble(), s, 1e-6);
  EXPECT_NEAR(rotation["y"].asDouble(), s, 1e-6);

  EXPECT_THROW(set("position", Json::object({{"q", 1.0}})),
               PhJsonRpcPeer::Error);
}

// A timeline goes out whole, down to each key, and comes back as it went out:
// a track's kind and the frame rate (ints that read as their enums' names)
// take the names. Before, the keys were cut off as "$object" eight levels
// down, and a name written back failed with "bad variant access".
TEST(PhReflectionRpcValues, ATimelineTravelsWholeAndTakesEnumNamesBack) {
  auto component = std::make_shared<PhTimelineComponent3d>();
  const std::string id = component->id();
  const Json key0 = Json::object({{"time", 0.0}, {"value", 1.0}});
  const Json key1 = Json::object({{"time", 2.0}, {"value", 3.0}});
  const Json animation = Json::object(
      {{"tracks",
        Json::array({Json::object(
            {{"path", "position"},
             {"typeName", "Vector3f"},
             {"channels", Json::array({Json::object(
                              {{"keys", Json::array({key0, key1})}})})}})})}});
  PhReflectionRpc::setProperty(Json::object(
      {{"object", id},
       {"property", "timeline"},
       {"value",
        Json::object(
            {{"frameRate", "Fps_30"},
             {"tracks",
              Json::array(
                  {Json::object({{"kind", "Media"}, {"name", "video"}}),
                   Json::object(
                       {{"kind", "Animation"},
                        {"name", "cube"},
                        {"clips", Json::array({Json::object(
                                      {{"start", 1.0},
                                       {"animation", animation}})})}})})}})}}));

  const PhTimeline timeline = component->timeline();
  EXPECT_EQ(timeline.frameRate(), PhFrameRate::Fps_30);
  ASSERT_EQ(timeline.tracks().size(), 2u);
  EXPECT_EQ(timeline.tracks()[0].kind, PhTimelineTrackKind::Media);
  EXPECT_EQ(timeline.tracks()[1].kind, PhTimelineTrackKind::Animation);

  const Json read = PhReflectionRpc::getProperty(
      Json::object({{"object", id}, {"property", "timeline"}}));
  EXPECT_EQ(read["frameRate"], "Fps_30");
  EXPECT_EQ(read["tracks"][0]["kind"], "Media");
  const Json &keys = read["tracks"][1]["clips"][0]["animation"]["tracks"][0]
                         ["channels"][0]["keys"];
  ASSERT_TRUE(keys.isArray()) << read.toJson();
  ASSERT_EQ(keys.size(), 2u);
  EXPECT_DOUBLE_EQ(keys[1]["value"].asDouble(), 3.0);
}

// A reference is assigned by id and arrives as the object. Before, an id stored
// an empty reference and the call still answered true.
// A JSON object into a map property is the map. Before, the object was never
// turned into the map's own type, so the property was set to an empty map and
// the call answered true.
TEST(PhReflectionRpcValues, AnObjectFillsAMap) {
  auto node = std::make_shared<PhLookupNode>();
  PhReflectionRpc::setProperty(Json::object(
      {{"object", node->id()},
       {"property", "table"},
       {"value", Json::object({{"9BD6C8CA", "0"}, {"9B77C3CA", "1"}})}}));
  const std::map<std::string, std::string> expected{{"9BD6C8CA", "0"},
                                                    {"9B77C3CA", "1"}};
  EXPECT_EQ(node->table(), expected);
}

TEST(PhReflectionRpcReferences, AssignByIdOrFailLoudly) {
  auto component = std::make_shared<PhMeshComponent3d>();
  auto mesh = std::make_shared<PhMesh3dResource>();
  auto material = std::make_shared<PhPbrMaterial3dResource>();
  const std::string id = component->id();
  auto setMesh = [&id](Json value) {
    return PhReflectionRpc::setProperty(Json::object(
        {{"object", id}, {"property", "mesh"}, {"value", std::move(value)}}));
  };

  setMesh(mesh->id());
  EXPECT_EQ(component->mesh().get(), mesh.get());
  EXPECT_EQ(PhReflectionRpc::getProperty(
                Json::object({{"object", id}, {"property", "mesh"}})),
            Json::object({{"$ref", mesh->id()}}));

  setMesh(Json::object({{"$ref", mesh->id()}}));
  EXPECT_EQ(component->mesh().get(), mesh.get());

  EXPECT_THROW(setMesh(material->id()), PhJsonRpcPeer::Error);
  EXPECT_THROW(setMesh("no-such-id"), PhJsonRpcPeer::Error);
  EXPECT_EQ(component->mesh().get(), mesh.get()); // untouched by failures

  setMesh(nullptr);
  EXPECT_EQ(component->mesh().get(), nullptr);
}

// Reported: a script source's asset, given by id inside the value, stayed an
// empty reference -- the field was registered through a lambda, so it was
// neither typed as a reference nor resolved, and was even saved as nothing.
// It is written and read the way a top-level reference is.
TEST(PhReflectionRpcReferences, AReferenceInsideAValueIsGivenById) {
  auto node = std::make_shared<PhNode3d>();
  auto script = std::make_shared<PhScriptResource>();
  const std::string id = node->id();

  PhReflectionRpc::setProperty(
      Json::object({{"object", id},
                    {"property", "script"},
                    {"value", Json::object({{"asset", script->id()}})}}));
  const Json read = PhReflectionRpc::getProperty(
      Json::object({{"object", id}, {"property", "script"}}));
  EXPECT_EQ(read["asset"], Json::object({{"$ref", script->id()}}))
      << read.toJson();

  EXPECT_THROW(PhReflectionRpc::setProperty(Json::object(
                   {{"object", id},
                    {"property", "script"},
                    {"value", Json::object({{"asset", "no-such-id"}})}})),
               PhJsonRpcPeer::Error);
}

// A list of references by id: every element the object with that id, held as
// the type the list names -- a PBR material in a list of materials. Wrapped
// as its own most derived type it was taken as nothing, and the renderer got a
// list of empty slots: a mesh that drew nothing.
TEST(PhReflectionRpcReferences, AListOfReferencesHoldsTheObjects) {
  auto renderer = std::make_shared<PhMeshRendererComponent3d>();
  auto first = std::make_shared<PhPbrMaterial3dResource>();
  auto second = std::make_shared<PhPbrMaterial3dResource>();

  PhReflectionRpc::setProperty(
      Json::object({{"object", renderer->id()},
                    {"property", "materials"},
                    {"value", Json::array({first->id(), second->id()})}}));
  const auto materials = renderer->materials();
  ASSERT_EQ(materials.size(), 2u);
  EXPECT_EQ(materials[0].get(), first.get());
  EXPECT_EQ(materials[1].get(), second.get());
}

// An id given where a node is declared names a node: a scene's id handed to a
// command as its parent node crashed the command when it ran.
TEST(PhReflectionRpcReferences, AnIdOfTheWrongTypeIsRefused) {
  PhTypeInfo *command = PhTypeRegistry::findType("InstantiateAsset3dCommand");
  ASSERT_NE(command, nullptr);
  auto node = std::make_shared<PhNode3d>();
  auto mesh = std::make_shared<PhMesh3dResource>();
  auto args = [](const std::string &parent) {
    return Json::object({{"args", Json::array({parent, "some.asset"})}});
  };
  EXPECT_TRUE(
      PhReflectionRpc::createInstance(*command, args(node->id())).isValid());
  try {
    PhReflectionRpc::createInstance(*command, args(mesh->id()));
    ADD_FAILURE() << "a mesh was taken as a node";
  } catch (const PhJsonRpcPeer::Error &error) {
    EXPECT_NE(error.message.find("not a"), std::string::npos) << error.message;
  }
}

// With no carrier of its own, an image travels as a PNG in the JSON; one that
// has a way to send pictures takes them and says what stands in their place.
TEST(PhReflectionRpc, AnImageIsAPngUnlessTheCarrierTakesIt) {
  const PhVariant value(
      PhImage::createSolid(30, 10, PhColor(0.0f, 1.0f, 0.0f)));

  const Json inline_ = PhReflectionRpc::toJson(value);
  EXPECT_EQ(inline_["$image"]["mimeType"], "image/png");
  EXPECT_EQ(inline_["$image"]["width"], 30);
  // The PNG signature, base64-encoded.
  EXPECT_EQ(inline_["$image"]["data"].asString().rfind("iVBORw0KGgo", 0), 0u);

  int taken = 0;
  {
    PhReflectionRpc::ScopedImageSink sink([&taken](const PhImage &image) {
      ++taken;
      return Json::object({{"taken", image.width()}});
    });
    EXPECT_EQ(PhReflectionRpc::toJson(value), Json::object({{"taken", 30}}));
  }
  EXPECT_EQ(taken, 1);
  EXPECT_TRUE(PhReflectionRpc::toJson(value).has("$image"));

  // Shrunk to what the carrier can take, keeping the proportions.
  const Json small = PhReflectionRpc::encodeImage(*value.getAs<PhImage>(), 15);
  EXPECT_EQ(small["width"], 15);
  EXPECT_EQ(small["height"], 5);
}
