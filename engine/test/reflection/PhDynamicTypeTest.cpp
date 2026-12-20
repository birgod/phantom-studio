#include <core/PhObject.hpp>
#include <network/PhReflectionRpc.hpp>
#include <reflection/PhModuleInfo.hpp>
#include <reflection/PhReflection.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <serialization/PhArchive.hpp>
#include <serialization/PhReflectionArchive.hpp>

#include <algorithm>
#include <map>
#include <string>

#include <gtest/gtest.h>

// A dynamic type stands in for a script class: it has a name, a native base and
// properties, but no C++ class of its own. These tests use a hand-built one so
// the foundation can be proven without a scripting language in the picture.
namespace {

// The native base a script class would derive from.
class DynamicTestBase : public PhObject {
public:
  int baseValue = 1;
};

// The host: a C++ object that reports a type it was told about at runtime,
// exactly as a scripted component will. Its "script state" is a plain map.
class DynamicTestHost : public DynamicTestBase {
public:
  PhTypeInfo *scriptType = nullptr;
  std::map<std::string, PhVariant> members;

  PhTypeInfo *typeInfo() const override {
    return scriptType ? scriptType : PhObject::typeInfo();
  }
};

// Property accessors that read and write the host's member map -- the stand-in
// for calling into a script instance.
void addScriptProperty(PhTypeInfo *type, const std::string &name,
                       PhTypeInfo *valueType) {
  PhPropertyInfo prop;
  prop.setName(name);
  prop.setType(valueType);
  prop.setGetter([name](void *obj) -> PhVariant {
    auto *host = static_cast<DynamicTestHost *>(obj);
    auto it = host->members.find(name);
    return it == host->members.end() ? PhVariant() : it->second;
  });
  prop.setSetter([name](void *obj, const PhVariant &value) {
    static_cast<DynamicTestHost *>(obj)->members[name] = value;
    return true;
  });
  type->addProperty(std::move(prop));
}

class PhDynamicTypeTest : public ::testing::Test {
protected:
  void SetUp() override {
    base = PhTypeRegistry::findType("DynamicTestBase");
    ASSERT_NE(base, nullptr);
    type = PhTypeRegistry::registerDynamicType(typeName, base);
    ASSERT_NE(type, nullptr);
    addScriptProperty(type, "speed", PhTypeRegistry::getType<double>());
    addScriptProperty(type, "label", PhTypeRegistry::getType<std::string>());
  }

  void TearDown() override {
    EXPECT_TRUE(PhTypeRegistry::unregisterDynamicType(typeName));
  }

  const std::string typeName = "DynamicSpinner";
  PhTypeInfo *base = nullptr;
  PhTypeInfo *type = nullptr;
};

} // namespace

PH_REGISTRATION {
  PhType<DynamicTestBase>("DynamicTestBase")
      .module("Test")
      .constructor<>()
      .base<PhObject>()
      .property("baseValue", &DynamicTestBase::baseValue);
}

TEST_F(PhDynamicTypeTest, RegistersUnderItsNameAndReportsItsBase) {
  EXPECT_EQ(PhTypeRegistry::findType(typeName), type);
  EXPECT_TRUE(PhTypeRegistry::isDynamicType(type));
  EXPECT_FALSE(PhTypeRegistry::isDynamicType(base));
  EXPECT_TRUE(type->isDerivedFrom(base));

  const auto derived = PhTypeRegistry::getAllDerivedTypes(base);
  EXPECT_NE(std::find(derived.begin(), derived.end(), type), derived.end());

  const auto all = PhTypeRegistry::allTypes();
  EXPECT_NE(std::find(all.begin(), all.end(), type), all.end());
}

TEST_F(PhDynamicTypeTest, NameMayNotShadowAnExistingType) {
  EXPECT_EQ(PhTypeRegistry::registerDynamicType(typeName, base), nullptr);
  EXPECT_EQ(PhTypeRegistry::registerDynamicType("DynamicTestBase", base),
            nullptr);
  // Still the one registered by SetUp.
  EXPECT_EQ(PhTypeRegistry::findType(typeName), type);
}

// The point of the whole exercise: an instance answers the generic PhObject
// surface with its script type, so every reflection-driven feature follows.
TEST_F(PhDynamicTypeTest, InstanceReportsTheDynamicTypeThroughPhObject) {
  DynamicTestHost host;
  host.scriptType = type;

  EXPECT_EQ(host.typeInfo(), type);
  EXPECT_EQ(host.typeName(), typeName);
  EXPECT_TRUE(host.isInstanceOf(typeName));
  EXPECT_TRUE(host.isInstanceOf("DynamicTestBase"));

  const auto names = host.typeInfo()->allPropertyNames();
  EXPECT_NE(std::find(names.begin(), names.end(), "speed"), names.end());
  // Base-class properties stay reachable through the dynamic type.
  EXPECT_NE(std::find(names.begin(), names.end(), "baseValue"), names.end());
}

TEST_F(PhDynamicTypeTest, PropertiesReadAndWriteThroughTheGenericApi) {
  DynamicTestHost host;
  host.scriptType = type;

  EXPECT_TRUE(host.setProperty("speed", 90.0));
  EXPECT_TRUE(host.setProperty("label", std::string("spin")));
  EXPECT_DOUBLE_EQ(host.getProperty("speed").toDouble(), 90.0);
  EXPECT_EQ(host.getProperty("label").toString(), "spin");

  // The native base's property is still the base's, not the map's.
  EXPECT_TRUE(host.setProperty("baseValue", 7));
  EXPECT_EQ(host.baseValue, 7);
  EXPECT_TRUE(host.members.find("baseValue") == host.members.end());
}

TEST_F(PhDynamicTypeTest, SerializesAndRestoresByName) {
  DynamicTestHost saved;
  saved.scriptType = type;
  saved.setProperty("speed", 12.5);
  saved.setProperty("label", std::string("saved"));
  saved.baseValue = 3;

  const PhArchive node = PhReflectionArchive::save(&saved, saved.typeInfo());
  const PhArchive *typeNode = node.find("__type");
  ASSERT_NE(typeNode, nullptr);
  EXPECT_EQ(typeNode->asString(), typeName);

  // Restoring goes the way a scene load does: resolve the written name back to
  // a type, then apply the node.
  PhTypeInfo *resolved = PhTypeRegistry::findType(typeNode->asString());
  ASSERT_EQ(resolved, type);

  DynamicTestHost loaded;
  loaded.scriptType = resolved;
  ASSERT_TRUE(PhReflectionArchive::load(&loaded, resolved, node));

  EXPECT_DOUBLE_EQ(loaded.getProperty("speed").toDouble(), 12.5);
  EXPECT_EQ(loaded.getProperty("label").toString(), "saved");
  EXPECT_EQ(loaded.baseValue, 3);
}

TEST_F(PhDynamicTypeTest, UnregisterRemovesItFromEveryIndex) {
  ASSERT_TRUE(PhTypeRegistry::unregisterDynamicType(typeName));

  EXPECT_EQ(PhTypeRegistry::findType(typeName), nullptr);
  const auto derived = PhTypeRegistry::getAllDerivedTypes(base);
  EXPECT_EQ(std::find(derived.begin(), derived.end(), type), derived.end());

  // Re-register so TearDown's expectation still describes the normal path.
  type = PhTypeRegistry::registerDynamicType(typeName, base);
  ASSERT_NE(type, nullptr);
}

// A script's member holds a script's enum by its type. Both are declared again
// when their files reload, in either order, so the type is the same one before
// and after.
TEST_F(PhDynamicTypeTest, AnEnumDeclaredAgainIsTheSameType) {
  PhEnumInfo *season = PhTypeRegistry::registerDynamicEnum("DynamicSeason");
  ASSERT_NE(season, nullptr);
  season->addValue("Spring", 1);
  season->addValue("Summer", 2);
  PhTypeInfo *seasonType = PhTypeRegistry::findType("DynamicSeason");
  addScriptProperty(type, "season", seasonType);
  const PhPropertyInfo *property = type->findProperty("season");
  ASSERT_NE(property, nullptr);
  ASSERT_EQ(property->enumInfo(), season);

  ASSERT_TRUE(PhTypeRegistry::unregisterDynamicType("DynamicSeason"));
  EXPECT_EQ(PhTypeRegistry::findEnumInfo("DynamicSeason"), nullptr);
  EXPECT_EQ(property->type(), seasonType) << "what it held is still readable";
  EXPECT_EQ(property->enumInfo(), nullptr);

  PhEnumInfo *again = PhTypeRegistry::registerDynamicEnum("DynamicSeason");
  ASSERT_NE(again, nullptr);
  EXPECT_TRUE(again->values().empty());
  EXPECT_EQ(PhTypeRegistry::findType("DynamicSeason"), seasonType);
  EXPECT_EQ(property->enumInfo(), again);
  EXPECT_TRUE(PhTypeRegistry::unregisterDynamicType("DynamicSeason"));
}

// Its value is a number, whatever the one who writes it calls it, and the file
// says the name.
TEST_F(PhDynamicTypeTest, AScriptEnumIsWrittenByNameAndHeldAsItsNumber) {
  PhEnumInfo *season = PhTypeRegistry::registerDynamicEnum("DynamicSeason");
  ASSERT_NE(season, nullptr);
  season->addValue("Spring", 1);
  season->addValue("Summer", 2);
  addScriptProperty(type, "season", PhTypeRegistry::findType("DynamicSeason"));
  PhPropertyInfo *property = type->findProperty("season");
  ASSERT_NE(property, nullptr);

  DynamicTestHost host;
  host.scriptType = type;
  using Json = PhReflectionRpc::Json;
  EXPECT_TRUE(property->setValue(
      &host, PhReflectionRpc::fromJson(Json("Summer"), *property, &host)));
  EXPECT_EQ(host.getProperty("season").toInt64(), 2);
  EXPECT_EQ(PhReflectionRpc::toJson(*property, &host), Json("Summer"));
  EXPECT_TRUE(property->setValue(
      &host, PhReflectionRpc::fromJson(Json(1), *property, &host)));
  EXPECT_EQ(host.getProperty("season").toInt64(), 1);

  const PhArchive saved = PhReflectionArchive::save(&host, type);
  ASSERT_NE(saved.find("season"), nullptr);
  EXPECT_EQ(saved.find("season")->asString(), "Spring");
  DynamicTestHost loaded;
  loaded.scriptType = type;
  ASSERT_TRUE(PhReflectionArchive::load(&loaded, type, saved));
  EXPECT_EQ(loaded.getProperty("season").toInt64(), 1);
  EXPECT_TRUE(PhTypeRegistry::unregisterDynamicType("DynamicSeason"));
}

// Its module is where a type is found; one made for dynamic types goes with the
// last of them.
TEST_F(PhDynamicTypeTest, ItsModuleLastsAsLongAsItHoldsOne) {
  PhTypeInfo *walker =
      PhTypeRegistry::registerDynamicType("DynamicWalker", base, "DynamicTest");
  ASSERT_NE(walker, nullptr);
  PhEnumInfo *season =
      PhTypeRegistry::registerDynamicEnum("DynamicSeason", "DynamicTest");
  ASSERT_NE(season, nullptr);
  const PhModuleInfo *module = PhTypeRegistry::findModule("DynamicTest");
  ASSERT_NE(module, nullptr);
  EXPECT_EQ(walker->module(), module);
  EXPECT_EQ(module->types().size(), 2u);
  const auto enums = PhTypeRegistry::allEnums();
  EXPECT_NE(std::find(enums.begin(), enums.end(), season), enums.end());

  EXPECT_TRUE(PhTypeRegistry::unregisterDynamicType("DynamicWalker"));
  EXPECT_EQ(walker->module(), nullptr);
  EXPECT_EQ(module->types().size(), 1u);
  EXPECT_TRUE(PhTypeRegistry::unregisterDynamicType("DynamicSeason"));
  EXPECT_EQ(PhTypeRegistry::findModule("DynamicTest"), nullptr);
}
