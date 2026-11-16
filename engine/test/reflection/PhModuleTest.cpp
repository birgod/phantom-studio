#include <math/PhMath.hpp>
#include <reflection/PhModuleInfo.hpp>
#include <reflection/PhReflection.hpp>

#include <string>

#include <gtest/gtest.h>

namespace {

int addInts(int a, int b) { return a + b; }
std::string repeatText(const std::string &text, int times) {
  std::string result;
  for (int i = 0; i < times; ++i)
    result += text;
  return result;
}
void noReturn(int) {}

enum class ModuleColor { Red, Green };

struct ModuleWidget {
  int size = 0;
};

// Interleaved declarations: every trailing modifier must bind to the member it
// follows, not to whatever was registered last.
struct ScopedTarget {
  int alpha = 0;
  int beta = 0;
  int firstMethod(int a, int b) { return a + b; }
  int secondMethod(int a) { return a; }
};

// An enum a property reaches before the enum itself is declared: the order
// translation units register in is unspecified.
struct LateHolder {
  enum class Shade { Light, Dark };
  Shade shade = Shade::Light;
};

} // namespace

PH_REGISTRATION {
  PhType<LateHolder>("LateHolder").property("shade", &LateHolder::shade);
}

PH_REGISTRATION {
  PhEnum<LateHolder::Shade>("LateShade")
      .value("Light", LateHolder::Shade::Light)
      .value("Dark", LateHolder::Shade::Dark);
}

PH_REGISTRATION {
  PhType<ModuleWidget>("ModuleWidget")
      .constructor<>()
      .property("size", &ModuleWidget::size)
      .constant("MaxSize", 4096)
      .constant("DefaultLabel", std::string("widget"));

  PhEnum<ModuleColor>("ModuleColor")
      .value("Red", ModuleColor::Red)
      .value("Green", ModuleColor::Green)
      .value_meta("label", "Leaf green");

  PhType<ScopedTarget>("ScopedTarget")
      .constructor<>()
      .property("alpha", &ScopedTarget::alpha)
      .meta("tag", "on-alpha")
      .method("firstMethod", &ScopedTarget::firstMethod)
      .params({"a", "b"})
      .meta("tag", "on-first")
      .property("beta", &ScopedTarget::beta)
      .meta("tag", "on-beta")
      .method("secondMethod", &ScopedTarget::secondMethod)
      .params({"only"})
      .meta("tag", "on-second")
      .defaults({7});

  PhModule("Test.Sub")
      .module_meta("doc", "module fixture")
      .constant("Answer", 42)
      .meta("unit", "count")
      .constant("Ratio", 0.5)
      .function("addInts", &addInts)
      .params({"a", "b"})
      .function("repeatText", &repeatText)
      .params({"text", "times"})
      .defaults({2})
      .function("noReturn", &noReturn)
      .type<ModuleWidget>();
}

TEST(PhModuleTest, RegistersAndNests) {
  PhModuleInfo *module = PhTypeRegistry::getModule("Test.Sub");
  ASSERT_NE(module, nullptr);
  EXPECT_EQ(module->getName(), "Test.Sub");
  EXPECT_EQ(module->getShortName(), "Sub");

  PhModuleInfo *parent = module->getParent();
  ASSERT_NE(parent, nullptr);
  EXPECT_EQ(parent->getName(), "Test");
  EXPECT_EQ(parent->getSubmodules().size(), 1u);
  EXPECT_EQ(parent->getSubmodules()[0], module);

  // The intermediate module is chained up to the root.
  ASSERT_NE(parent->getParent(), nullptr);
  EXPECT_EQ(parent->getParent(), PhTypeRegistry::getRootModule());
  EXPECT_TRUE(PhTypeRegistry::getRootModule()->getName().empty());
}

TEST(PhModuleTest, ReRegistrationExtendsSameModule) {
  PhModuleInfo *first = PhModule("Test.Sub").getModuleInfo();
  EXPECT_EQ(first, PhTypeRegistry::getModule("Test.Sub"));
}

TEST(PhModuleTest, Constants) {
  PhModuleInfo *module = PhTypeRegistry::getModule("Test.Sub");
  ASSERT_NE(module, nullptr);
  EXPECT_EQ(module->getConstants().size(), 2u);

  const PhConstantInfo *answer = module->getConstant("Answer");
  ASSERT_NE(answer, nullptr);
  EXPECT_EQ(answer->getValue().toInteger(), 42);
  ASSERT_NE(answer->getType(), nullptr);
  EXPECT_EQ(answer->getType()->getKind(), PhTypeKind::Primitive);
  EXPECT_EQ(answer->getMetadata("unit").toString(), "count");

  const PhConstantInfo *ratio = module->getConstant("Ratio");
  ASSERT_NE(ratio, nullptr);
  EXPECT_DOUBLE_EQ(ratio->getValue().toReal(), 0.5);

  EXPECT_EQ(module->getConstant("Missing"), nullptr);
  EXPECT_EQ(module->getMetadata("doc").toString(), "module fixture");
}

TEST(PhModuleTest, CallsFreeFunctions) {
  PhModuleInfo *module = PhTypeRegistry::getModule("Test.Sub");
  ASSERT_NE(module, nullptr);

  PhMethodInfo *add = module->getFunction("addInts");
  ASSERT_NE(add, nullptr);
  // Free functions are static methods: no object, and every binding layer can
  // reuse its method path.
  EXPECT_TRUE(add->isStatic());
  EXPECT_EQ(add->getParameterCount(), 2u);
  EXPECT_EQ(add->getParameters()[0].getName(), "a");

  const std::vector<PhVariant> args = {PhVariant(2), PhVariant(3)};
  PhInvokeResult result = add->tryCall(nullptr, args);
  ASSERT_TRUE(result.success) << result.diagnostic;
  EXPECT_EQ(result.value.toInteger(), 5);
}

TEST(PhModuleTest, FreeFunctionDefaultsAndVoid) {
  PhModuleInfo *module = PhTypeRegistry::getModule("Test.Sub");
  ASSERT_NE(module, nullptr);

  PhMethodInfo *repeat = module->getFunction("repeatText");
  ASSERT_NE(repeat, nullptr);
  EXPECT_EQ(repeat->getRequiredParameterCount(), 1u);

  const std::vector<PhVariant> withDefault = {PhVariant(std::string("ab"))};
  PhInvokeResult defaulted = repeat->tryCall(nullptr, withDefault);
  ASSERT_TRUE(defaulted.success) << defaulted.diagnostic;
  EXPECT_EQ(defaulted.value.toString(), "abab");

  const std::vector<PhVariant> explicitArgs = {PhVariant(std::string("x")),
                                               PhVariant(3)};
  PhInvokeResult explicitCall = repeat->tryCall(nullptr, explicitArgs);
  ASSERT_TRUE(explicitCall.success) << explicitCall.diagnostic;
  EXPECT_EQ(explicitCall.value.toString(), "xxx");

  PhMethodInfo *voidFn = module->getFunction("noReturn");
  ASSERT_NE(voidFn, nullptr);
  const std::vector<PhVariant> voidArgs = {PhVariant(1)};
  EXPECT_TRUE(voidFn->tryCall(nullptr, voidArgs).success);
}

TEST(PhModuleTest, WrongArgumentCountFails) {
  PhMethodInfo *add =
      PhTypeRegistry::getModule("Test.Sub")->getFunction("addInts");
  ASSERT_NE(add, nullptr);
  const std::vector<PhVariant> tooFew = {PhVariant(1)};
  PhInvokeResult result = add->tryCall(nullptr, tooFew);
  EXPECT_FALSE(result.success);
  EXPECT_FALSE(result.diagnostic.empty());
}

TEST(PhModuleTest, TypeMembership) {
  PhModuleInfo *module = PhTypeRegistry::getModule("Test.Sub");
  ASSERT_NE(module, nullptr);
  ASSERT_EQ(module->getTypes().size(), 1u);
  EXPECT_EQ(module->getTypes()[0], PhTypeRegistry::getType<ModuleWidget>());
}

TEST(PhModuleTest, ClassConstants) {
  PhTypeInfo *type = PhTypeRegistry::getType<ModuleWidget>();
  ASSERT_NE(type, nullptr);
  EXPECT_EQ(type->getConstants().size(), 2u);

  const PhConstantInfo *maxSize = type->getConstant("MaxSize");
  ASSERT_NE(maxSize, nullptr);
  EXPECT_EQ(maxSize->getValue().toInteger(), 4096);

  const PhConstantInfo *label = type->getConstant("DefaultLabel");
  ASSERT_NE(label, nullptr);
  EXPECT_EQ(label->getValue().toString(), "widget");

  EXPECT_EQ(type->getConstant("Nope"), nullptr);
}

TEST(PhModuleTest, EnumValueMetadata) {
  PhEnumInfo *enumInfo = PhTypeRegistry::getEnumInfoByName("ModuleColor");
  ASSERT_NE(enumInfo, nullptr);
  ASSERT_EQ(enumInfo->getValues().size(), 2u);
  EXPECT_EQ(enumInfo->getValues()[1].getName(), "Green");
  EXPECT_EQ(enumInfo->getValues()[1].getMetadata("label").toString(),
            "Leaf green");
  EXPECT_FALSE(enumInfo->getValues()[0].getMetadata("label").isValid());
}

// The engine's own math module, proving the facility carries real declarations
// rather than only test fixtures.
TEST(PhModuleTest, EngineMathModule) {
  PhModuleInfo *math = PhTypeRegistry::getModule("Math");
  ASSERT_NE(math, nullptr);

  const PhConstantInfo *pi = math->getConstant("PI");
  ASSERT_NE(pi, nullptr);
  EXPECT_DOUBLE_EQ(pi->getValue().toReal(), PH_PI_D);

  PhMethodInfo *deg2radFn = math->getFunction("deg2rad");
  ASSERT_NE(deg2radFn, nullptr);
  const std::vector<PhVariant> args = {PhVariant(180.0)};
  PhInvokeResult result = deg2radFn->tryCall(nullptr, args);
  ASSERT_TRUE(result.success) << result.diagnostic;
  EXPECT_DOUBLE_EQ(result.value.toReal(), PH_PI_D);
}

// The scoped builder exists to make this impossible to get wrong: with the old
// "applies to the last registered member" modifiers, interleaving properties
// and methods silently moved annotations onto the wrong member.
TEST(PhModuleTest, ScopedModifiersBindToTheirOwnMember) {
  PhTypeInfo *type = PhTypeRegistry::getType<ScopedTarget>();
  ASSERT_NE(type, nullptr);

  ASSERT_NE(type->getProperty("alpha"), nullptr);
  EXPECT_EQ(type->getProperty("alpha")->getMetadata("tag").toString(),
            "on-alpha");
  ASSERT_NE(type->getProperty("beta"), nullptr);
  EXPECT_EQ(type->getProperty("beta")->getMetadata("tag").toString(),
            "on-beta");

  PhMethodInfo *first = type->getMethod("firstMethod");
  ASSERT_NE(first, nullptr);
  EXPECT_EQ(first->getMetadata("tag").toString(), "on-first");
  ASSERT_EQ(first->getParameterCount(), 2u);
  EXPECT_EQ(first->getParameters()[0].getName(), "a");
  EXPECT_EQ(first->getParameters()[1].getName(), "b");
  EXPECT_EQ(first->getRequiredParameterCount(), 2u);

  PhMethodInfo *second = type->getMethod("secondMethod");
  ASSERT_NE(second, nullptr);
  EXPECT_EQ(second->getMetadata("tag").toString(), "on-second");
  ASSERT_EQ(second->getParameterCount(), 1u);
  EXPECT_EQ(second->getParameters()[0].getName(), "only");
  // The default landed on secondMethod, not on the method declared before it.
  EXPECT_EQ(second->getRequiredParameterCount(), 0u);

  PhInvokeResult defaulted = second->tryCall(nullptr, std::vector<PhVariant>{});
  ASSERT_FALSE(defaulted.success); // needs an object; defaults still applied
  ScopedTarget target;
  PhInvokeResult called = second->tryCall(&target, std::vector<PhVariant>{});
  ASSERT_TRUE(called.success) << called.diagnostic;
  EXPECT_EQ(called.value.toInteger(), 7);
}

TEST(PhModuleTest, ATypeReachedBeforeItsDeclarationTakesTheDeclaredName) {
  PhTypeInfo *shade = PhTypeRegistry::getType<LateHolder::Shade>();
  ASSERT_NE(shade, nullptr);
  EXPECT_EQ(shade->getName(), "LateShade");
  EXPECT_EQ(PhTypeRegistry::getTypeByName("LateShade"), shade);
  EXPECT_EQ(PhTypeRegistry::getTypeByName(
                PhTypeTraits::typeNameOf<LateHolder::Shade>()),
            nullptr);
  ASSERT_NE(shade->getEnumInfo(), nullptr);
  EXPECT_EQ(shade->getEnumInfo()->getName(), "LateShade");

  PhPropertyInfo *property =
      PhTypeRegistry::getType<LateHolder>()->getProperty("shade");
  ASSERT_NE(property, nullptr);
  EXPECT_EQ(property->getType(), shade);
}
