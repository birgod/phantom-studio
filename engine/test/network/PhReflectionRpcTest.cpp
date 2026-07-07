#include "PhReflectionRpc.hpp"
#include "PhJsonRpcPeer.hpp"
#include "PhMemoryTransport.hpp"
#include "PhMethodInfo.hpp"
#include "PhObject.hpp"
#include "PhPropertyInfo.hpp"
#include "PhTypeInfo.hpp"
#include "PhTypeRegistry.hpp"
#include "PhVariant.hpp"
#include <gtest/gtest.h>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

using Json = PhReflectionRpc::Json;

namespace {

PhParameterInfo parameter(std::string name, const std::type_info &type) {
  PhParameterInfo info;
  info.setName(std::move(name));
  info.setType(&type);
  info.addMetadata("source", "test");
  return info;
}

// A reflected test object addressable via PhObjectRegistry by id.
class RpcCalc : public PhObject {
public:
  int sum = 0;
  std::string label;
  int add(int a, int b) {
    sum = a + b;
    return sum;
  }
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
    PhTypeInfo *type = PhTypeRegistry::registerType<RpcCalc>("RpcCalc");
    type->addMetadata("category", "Test");

    PhMethodInfo add;
    add.setName("add");
    add.setReturnType(&typeid(int));
    add.setParameters(
        {parameter("a", typeid(int)), parameter("b", typeid(int))});
    add.setInvoke([](void *obj, PhVariant *args, size_t) -> PhVariant {
      auto *c = static_cast<RpcCalc *>(obj);
      return PhVariant(c->add(args[0].toInt32(), args[1].toInt32()));
    });
    type->addMethod(std::move(add));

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
      return PhVariant(static_cast<RpcCalc *>(obj)->configure(*values));
    });
    type->addMethod(std::move(configure));

    PhPropertyInfo sum;
    sum.setName("sum");
    sum.setType(PhTypeRegistry::getType<int>());
    sum.addMetadata("unit", "count");
    sum.setGetter(
        [](void *obj) { return PhVariant(static_cast<RpcCalc *>(obj)->sum); });
    sum.setSetter([](void *obj, const PhVariant &v) {
      static_cast<RpcCalc *>(obj)->sum = v.toInt32();
    });
    type->addProperty(std::move(sum));

    PhPropertyInfo label;
    label.setName("label");
    label.setType(PhTypeRegistry::getType<std::string>());
    label.setGetter([](void *obj) {
      return PhVariant(static_cast<RpcCalc *>(obj)->label);
    });
    label.setSetter([](void *obj, const PhVariant &v) {
      static_cast<RpcCalc *>(obj)->label = v.toString();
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
  Json params = {
      {"object", object->getId()}, {"method", "add"}, {"args", {2, 3}}};
  auto res = client->call("reflect.call", params);
  ASSERT_TRUE(res.ok) << res.errorMessage;
  EXPECT_EQ(res.result.get<int>(), 5);
}

TEST_F(RpcFixture, CallMethodWithKeywordArguments) {
  Json params = {{"object", object->getId()},
                 {"method", "add"},
                 {"kwargs", {{"b", 6}, {"a", 4}}}};
  auto res = client->call("reflect.call", params);
  ASSERT_TRUE(res.ok) << res.errorMessage;
  EXPECT_EQ(res.result.get<int>(), 10);
}

TEST_F(RpcFixture, CallMethodWithJsonObjectArgument) {
  Json params = {{"object", object->getId()},
                 {"method", "configure"},
                 {"args", {{{"sum", 9}, {"label", "rpc"}}}}};
  auto res = client->call("reflect.call", params);
  ASSERT_TRUE(res.ok) << res.errorMessage;
  EXPECT_EQ(res.result.get<std::string>(), "rpc:9");
  EXPECT_EQ(object->sum, 9);
  EXPECT_EQ(object->label, "rpc");
}

TEST_F(RpcFixture, JsonVariantRoundTripSupportsContainers) {
  Json source = {{"name", "node"},
                 {"enabled", true},
                 {"values", Json::array({1, "two", false})},
                 {"nested", {{"x", 1.5}}}};
  PhVariant variant = PhReflectionRpc::fromJson(source);
  Json roundTrip = PhReflectionRpc::toJson(variant);
  EXPECT_EQ(roundTrip["name"], "node");
  EXPECT_EQ(roundTrip["enabled"], true);
  ASSERT_TRUE(roundTrip["values"].is_array());
  EXPECT_EQ(roundTrip["values"][0].get<int>(), 1);
  EXPECT_EQ(roundTrip["values"][1], "two");
  EXPECT_EQ(roundTrip["values"][2], false);
  EXPECT_EQ(roundTrip["nested"]["x"].get<double>(), 1.5);
}

TEST_F(RpcFixture, GetProperty) {
  object->sum = 17;
  auto res = client->call("reflect.get",
                          {{"object", object->getId()}, {"property", "sum"}});
  ASSERT_TRUE(res.ok) << res.errorMessage;
  EXPECT_EQ(res.result.get<int>(), 17);
}

TEST_F(RpcFixture, SetProperty) {
  auto res = client->call(
      "reflect.set",
      {{"object", object->getId()}, {"property", "sum"}, {"value", 42}});
  ASSERT_TRUE(res.ok) << res.errorMessage;
  EXPECT_EQ(object->sum, 42);
}

TEST_F(RpcFixture, GetAndSetManyProperties) {
  auto setRes = client->call(
      "reflect.setMany", {{"object", object->getId()},
                          {"values", {{"sum", 31}, {"label", "Bulk Rpc"}}}});
  ASSERT_TRUE(setRes.ok) << setRes.errorMessage;
  EXPECT_TRUE(setRes.result.get<bool>());
  EXPECT_EQ(object->sum, 31);
  EXPECT_EQ(object->label, "Bulk Rpc");

  auto getRes = client->call("reflect.getMany",
                             {{"object", object->getId()},
                              {"properties", Json::array({"sum", "label"})}});
  ASSERT_TRUE(getRes.ok) << getRes.errorMessage;
  EXPECT_EQ(getRes.result["sum"].get<int>(), 31);
  EXPECT_EQ(getRes.result["label"], "Bulk Rpc");

  auto allRes = client->call("reflect.getMany", {{"object", object->getId()}});
  ASSERT_TRUE(allRes.ok) << allRes.errorMessage;
  EXPECT_EQ(allRes.result["sum"].get<int>(), 31);
  EXPECT_EQ(allRes.result["label"], "Bulk Rpc");
}

TEST_F(RpcFixture, ObjectNotFound) {
  auto res = client->call(
      "reflect.call",
      {{"object", "does-not-exist"}, {"method", "add"}, {"args", {1, 2}}});
  EXPECT_FALSE(res.ok);
  EXPECT_EQ(res.errorCode, PhJsonRpcPeer::kInvalidParams);
}

TEST_F(RpcFixture, Describe) {
  auto res = client->call("reflect.describe", {{"type", "RpcCalc"}});
  ASSERT_TRUE(res.ok) << res.errorMessage;
  EXPECT_EQ(res.result["name"], "RpcCalc");
  EXPECT_TRUE(res.result["baseTypes"].is_array());
  EXPECT_EQ(res.result["metadata"]["category"], "Test");
  EXPECT_FALSE(res.result["abstract"].get<bool>());
  EXPECT_FALSE(res.result["singleton"].get<bool>());

  bool hasAdd = false;
  bool hasConfigure = false;
  bool hasSum = false;
  for (const auto &m : res.result["methods"]) {
    if (m["name"] == "add") {
      hasAdd = true;
      EXPECT_EQ(m["params"].get<int>(), 2);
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
  for (const auto &property : res.result["properties"]) {
    if (property["name"] == "sum") {
      hasSum = true;
      EXPECT_TRUE(property.contains("type"));
      EXPECT_EQ(property["metadata"]["unit"], "count");
    }
  }
  EXPECT_TRUE(hasAdd);
  EXPECT_TRUE(hasConfigure);
  EXPECT_TRUE(hasSum);
}

TEST_F(RpcFixture, DescribeObject) {
  object->sum = 12;
  object->label = "described";
  auto res =
      client->call("reflect.describeObject", {{"object", object->getId()}});
  ASSERT_TRUE(res.ok) << res.errorMessage;
  EXPECT_EQ(res.result["id"], object->getId());
  EXPECT_EQ(res.result["type"], "RpcCalc");
  EXPECT_EQ(res.result["typeMetadata"]["category"], "Test");
  EXPECT_TRUE(res.result["baseTypes"].is_array());

  bool hasSum = false;
  bool hasAdd = false;
  bool hasConfigure = false;
  for (const auto &property : res.result["properties"]) {
    if (property["name"] == "sum") {
      hasSum = true;
      EXPECT_EQ(property["value"].get<int>(), 12);
      EXPECT_FALSE(property["readOnly"].get<bool>());
      EXPECT_EQ(property["metadata"]["unit"], "count");
    }
  }
  for (const auto &method : res.result["methods"]) {
    if (method["name"] == "add") {
      hasAdd = true;
      EXPECT_EQ(method["params"].get<int>(), 2);
    }
    if (method["name"] == "configure") {
      hasConfigure = true;
      EXPECT_EQ(method["metadata"]["category"], "Config");
      EXPECT_EQ(method["parameters"][0]["metadata"]["source"], "test");
    }
  }
  EXPECT_TRUE(hasSum);
  EXPECT_TRUE(hasAdd);
  EXPECT_TRUE(hasConfigure);
}

TEST_F(RpcFixture, ListTypesIncludesRegistered) {
  auto res = client->call("reflect.listTypes", {});
  ASSERT_TRUE(res.ok) << res.errorMessage;
  bool found = false;
  for (const auto &name : res.result) {
    if (name == "RpcCalc") {
      found = true;
    }
  }
  EXPECT_TRUE(found);
}
