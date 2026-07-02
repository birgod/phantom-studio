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
#include <memory>
#include <mutex>

using Json = PhReflectionRpc::Json;

namespace {

// A reflected test object addressable via PhObjectRegistry by id.
class RpcCalc : public PhObject {
public:
  int sum = 0;
  int add(int a, int b) {
    sum = a + b;
    return sum;
  }
};

void registerRpcCalc() {
  static std::once_flag once;
  std::call_once(once, [] {
    PhTypeInfo *type = PhTypeRegistry::registerType<RpcCalc>("RpcCalc");

    PhMethodInfo add;
    add.setName("add");
    add.setParameterTypes({&typeid(int), &typeid(int)});
    add.setInvoke([](void *obj, PhVariant *args, size_t) -> PhVariant {
      auto *c = static_cast<RpcCalc *>(obj);
      return PhVariant(c->add(args[0].toInt32(), args[1].toInt32()));
    });
    type->addMethod(std::move(add));

    PhPropertyInfo sum;
    sum.setName("sum");
    sum.setGetter(
        [](void *obj) { return PhVariant(static_cast<RpcCalc *>(obj)->sum); });
    sum.setSetter([](void *obj, const PhVariant &v) {
      static_cast<RpcCalc *>(obj)->sum = v.toInt32();
    });
    type->addProperty(std::move(sum));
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

  bool hasAdd = false;
  for (const auto &m : res.result["methods"]) {
    if (m["name"] == "add") {
      hasAdd = true;
      EXPECT_EQ(m["params"].get<int>(), 2);
      ASSERT_EQ(m["parameters"].size(), 2);
      EXPECT_EQ(m["parameters"][0]["type"], "int");
      EXPECT_EQ(m["parameters"][1]["type"], "int");
    }
  }
  EXPECT_TRUE(hasAdd);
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
