// Coverage invariants over everything the engine registers with reflection.
//
// These do not test reflection itself (PhTypeTest does); they test that the
// engine actually *declares* what the bindings need. Scripting, MCP, the
// property panel and serialization can only see reflected members, so a type
// that forgets one is invisible rather than broken -- silent, and impossible to
// notice from the failing side.
//
// Known gaps are listed explicitly below and act as a ratchet: a new gap fails
// immediately, and closing a listed one fails too until its entry is deleted.
// The lists only shrink.

#include <PhEngine.hpp>
#include <asset/PhAssetMeta.hpp>
#include <core/PhObject.hpp>
#include <reflection/PhEnumInfo.hpp>
#include <reflection/PhModuleInfo.hpp>
#include <reflection/PhReflection.hpp>
#include <reflection/PhTypeTraits.hpp>

#include <algorithm>
#include <cctype>
#include <format>
#include <set>
#include <string>
#include <vector>

#include <gtest/gtest.h>

namespace {

// "Type::property" whose declared type could not be resolved to a PhTypeInfo.
const std::set<std::string> kUnresolvedPropertyTypes = {};

// Enum-typed properties whose enum has no declared values, so bindings can only
// show the raw integer.
const std::set<std::string> kEnumsWithoutValues = {};

// Members made unreachable by an identical later registration.
const std::set<std::string> kShadowedMembers = {};

// Properties named as one of a base type is. Both are saved under that name,
// the base's last, so what the type itself had is lost.
const std::set<std::string> kPropertiesNamedAsABases = {
    "DrawPlotNode::position",
    "ScriptResource::sourcePath",
    "SignalMixdownNode::width",
    "SignalSpatializeNode::width",
    "SurfaceMaterial3dResource::transparent",
};

// std::format has no range support here, so entries are joined by hand.
std::string join(const std::vector<std::string> &items) {
  std::string text;
  for (const std::string &item : items) {
    if (!text.empty())
      text += "\n  ";
    text += item;
  }
  return text;
}

std::vector<PhTypeInfo *> sortedTypes() {
  std::vector<PhTypeInfo *> types = PhTypeRegistry::allTypes();
  std::erase(types, nullptr);
  std::ranges::sort(types, {}, [](PhTypeInfo *t) { return t->name(); });
  return types;
}

// Reports `found` against `known`, so that both a new gap and a closed one are
// failures. `label` names what the entries are.
void expectMatchesKnownGaps(const std::set<std::string> &found,
                            const std::set<std::string> &known,
                            std::string_view label) {
  std::vector<std::string> appeared;
  std::ranges::set_difference(found, known, std::back_inserter(appeared));
  std::vector<std::string> closed;
  std::ranges::set_difference(known, found, std::back_inserter(closed));

  EXPECT_TRUE(appeared.empty())
      << "New " << label << " (" << appeared.size()
      << "). Declare the missing reflection, or add to the known list:\n  "
      << join(appeared);
  EXPECT_TRUE(closed.empty())
      << "Fixed " << label << " (" << closed.size()
      << "). Delete these from the known list so the ratchet keeps holding:\n  "
      << join(closed);
}

// The engine's module taxonomy, mirroring engine/src directory groups. Every
// one of these must exist and hold types, so a whole group silently losing its
// membership declarations is caught.
constexpr std::string_view kEngineModules[] = {
    "Audio",          "Core",       "Reflection",
    "Math",           "AI",         "ML",
    "Animation",      "Asset",      "Codec",
    "Command",        "Event",      "Gpu",
    "Media",          "Network",    "Os",
    "Output",         "Peripheral", "Physics",
    "Plugin",         "Resource",   "Scene",
    "SceneComposite", "Scene3d",    "SceneGraph",
    "Graph",          "Scripting",  "Serial",
};

// Class / enum types that belong to no module. Auto-registered entries (a
// pointer element type nobody declared) land here.
//
// Engine is deliberate rather than a gap: it is declared in engine/src itself,
// not in a group under it, and it is what the modules hang off. A script says
// `from PhantomEngine import PhEngine` -- the one name that needs no module to
// say where it came from.
const std::set<std::string> kModulelessTypes = {"Engine"};

} // namespace

// Every subsystem the engine owns is reflected: an unreflected one cannot be
// reached by name from Python, MCP or the console. The engine lists one by its
// C++ name, which resolves to no type.
TEST(ReflectionCoverage, SubsystemsAreReflected) {
  PhEngine &engine = PhEngine::instance();
  ASSERT_TRUE(engine.initialize());

  const std::vector<std::string> names = engine.subsystemTypeNames();
  EXPECT_FALSE(names.empty());
  for (const std::string &name : names)
    EXPECT_NE(PhTypeRegistry::findType(name), nullptr)
        << name << " is not reflected";

  engine.finalize();
}

// A property whose type did not resolve cannot be serialized, shown or bound:
// PhPropertyInfo::type() is how every consumer decides what it is.
TEST(ReflectionCoverage, PropertyTypesResolve) {
  std::set<std::string> found;
  for (PhTypeInfo *type : sortedTypes()) {
    for (size_t i = 0; i < type->propertyCount(); ++i) {
      const PhPropertyInfo *prop = type->getPropertyAt(i);
      if (prop && !prop->type())
        found.insert(std::format("{}::{}", type->name(), prop->name()));
    }
  }
  expectMatchesKnownGaps(found, kUnresolvedPropertyTypes,
                         "properties with an unresolved type");
}

// An enum type reaches the registry as soon as a property mentions it, but its
// values only exist once someone declares them with PhEnum / beginEnum. Until
// then the editor shows a bare integer instead of a combo box.
TEST(ReflectionCoverage, EnumPropertiesHaveValues) {
  std::set<std::string> found;
  for (PhTypeInfo *type : sortedTypes()) {
    for (size_t i = 0; i < type->propertyCount(); ++i) {
      const PhPropertyInfo *prop = type->getPropertyAt(i);
      if (!prop || !prop->type() || !prop->type()->isEnum())
        continue;
      const PhEnumInfo *enumInfo = prop->type()->enumInfo();
      if (!enumInfo || enumInfo->values().empty())
        found.insert(std::format("{}::{} ({})", type->name(), prop->name(),
                                 prop->type()->name()));
    }
  }
  expectMatchesKnownGaps(found, kEnumsWithoutValues,
                         "enum properties without declared values");
}

// Now that parameters resolve to a PhTypeInfo, an enum-typed parameter can be
// recognised at all -- with only a typeid there was no way to tell one from a
// plain integer, so this whole class of gap was invisible.
TEST(ReflectionCoverage, EnumParametersHaveValues) {
  std::set<std::string> found;
  for (PhTypeInfo *type : sortedTypes()) {
    for (size_t i = 0; i < type->methodCount(); ++i) {
      const PhMethodInfo *method = type->getMethodAt(i);
      if (!method)
        continue;
      for (const PhParameterInfo &parameter : method->parameters()) {
        PhTypeInfo *parameterType = parameter.type();
        if (!parameterType || !parameterType->isEnum())
          continue;
        const PhEnumInfo *enumInfo = parameterType->enumInfo();
        if (!enumInfo || enumInfo->values().empty())
          found.insert(std::format("{}::{}({})", type->name(), method->name(),
                                   parameterType->name()));
      }
    }
  }
  expectMatchesKnownGaps(found, kEnumsWithoutValues,
                         "enum parameters without declared values");
}

// What a reference refers to decides what the picker offers and what an id may
// resolve to, so it has to be a declared class: one only named by a property
// has no bases, and matches nothing.
TEST(ReflectionCoverage, ReferredTypesAreDeclared) {
  PhTypeInfo *object = PhTypeRegistry::getType<PhObject>();
  std::set<std::string> found;
  for (PhTypeInfo *type : sortedTypes())
    for (size_t i = 0; i < type->propertyCount(); ++i) {
      const PhPropertyInfo *prop = type->getPropertyAt(i);
      if (!prop)
        continue;
      for (PhTypeInfo *referred : {prop->refType(), prop->elementRefType()})
        if (referred && referred != object && !referred->isDerivedFrom(object))
          found.insert(std::format("{}::{} ({})", type->name(), prop->name(),
                                   referred->name()));
    }
  expectMatchesKnownGaps(found, {}, "references to an undeclared type");
}

// "New ..." makes an asset of the named type and chooses it, so the type has to
// be one an asset can be made of, and the property one that takes it: a
// reference to the type, or an id among choices (PhMeta::OptionsMethod).
TEST(ReflectionCoverage, NewAssetNamesACreatableType) {
  std::set<std::string> found;
  for (PhTypeInfo *type : sortedTypes())
    for (size_t i = 0; i < type->propertyCount(); ++i) {
      const PhPropertyInfo *prop = type->getPropertyAt(i);
      const std::string name = prop ? prop->meta(PhMeta::NewAsset) : "";
      if (name.empty())
        continue;
      const PhTypeInfo *made = PhTypeRegistry::findType(name);
      const PhTypeInfo *referred = prop->refType();
      if (!made || !made->meta(PhMeta::Creatable) ||
          !(referred ? made->isDerivedFrom(referred)
                     : !prop->meta(PhMeta::OptionsMethod).empty()))
        found.insert(std::format("{}::{}", type->name(), prop->name()));
    }
  EXPECT_TRUE(found.empty()) << [&] {
    std::string all;
    for (const auto &name : found)
      all += name + "\n";
    return all;
  }();
}

// A property is looked up by name alone, so a second one under the same name
// makes the first unreachable. Methods form overload sets and are resolved by
// argument list, so only an identical signature shadows.
TEST(ReflectionCoverage, NoDuplicateMemberNames) {
  std::vector<std::string> duplicates;
  for (PhTypeInfo *type : sortedTypes()) {
    std::set<std::string> propertyNames;
    for (size_t i = 0; i < type->propertyCount(); ++i) {
      const PhPropertyInfo *prop = type->getPropertyAt(i);
      if (prop && !propertyNames.insert(prop->name()).second)
        duplicates.push_back(
            std::format("property {}::{}", type->name(), prop->name()));
    }

    std::set<std::string> signatures;
    for (size_t i = 0; i < type->methodCount(); ++i) {
      const PhMethodInfo *method = type->getMethodAt(i);
      if (!method)
        continue;
      std::string signature = method->name();
      for (const std::type_info *parameter : method->parameterTypes())
        signature += "|" + std::string(parameter ? parameter->name() : "?");
      if (!signatures.insert(signature).second)
        duplicates.push_back(
            std::format("method {}::{}", type->name(), method->name()));
    }
  }

  std::set<std::string> found(duplicates.begin(), duplicates.end());
  expectMatchesKnownGaps(found, kShadowedMembers, "shadowed members");
}

// A node called its own size "width", as the box of every node has one: it was
// saved as that, and did nothing.
TEST(ReflectionCoverage, NoPropertyIsNamedAsOneOfABase) {
  std::set<std::string> found;
  for (const PhTypeInfo *type : sortedTypes()) {
    for (const PhTypeInfo *base : type->lineage()) {
      if (base == type)
        continue;
      for (const PhPropertyInfo &own : type->properties())
        for (const PhPropertyInfo &other : base->properties())
          if (own.name() == other.name())
            found.insert(std::format("{}::{}", type->name(), own.name()));
    }
  }
  expectMatchesKnownGaps(found, kPropertiesNamedAsABases,
                         "properties named as one of a base");
}

// A class or enum with no module sits at the root, where bindings cannot place
// it in any namespace. Primitives and containers are registered on demand and
// deliberately have none. Plugins declare their own module, so this covers them
// too once the engine has loaded them.
TEST(ReflectionCoverage, DeclaredTypesBelongToAModule) {
  std::set<std::string> found;
  for (PhTypeInfo *type : sortedTypes()) {
    const PhTypeKind kind = type->kind();
    if (kind != PhTypeKind::Class && kind != PhTypeKind::Enum)
      continue;
    // An inner enum belongs to its declaring type, which carries the module.
    if (const PhEnumInfo *enumInfo = type->enumInfo();
        enumInfo && enumInfo->isInnerEnum())
      continue;
    PhModuleInfo *module = type->module();
    if (!module || module->name().empty())
      found.insert(type->name());
  }
  expectMatchesKnownGaps(found, kModulelessTypes, "types with no module");
}

// Modules are how bindings organise the namespace, so a group that lost its
// declarations would quietly flatten everything back to the root.
TEST(ReflectionCoverage, EngineModulesArePopulated) {
  std::vector<std::string> missing;
  std::vector<std::string> empty;
  for (std::string_view name : kEngineModules) {
    PhModuleInfo *module = PhTypeRegistry::findModule(name);
    if (!module)
      missing.emplace_back(name);
    // A module of functions alone (ML: which backends there are) is in use.
    else if (module->types().empty() && module->functions().empty())
      empty.emplace_back(name);
  }
  EXPECT_TRUE(missing.empty())
      << "Modules that no longer exist:\n  " << join(missing);
  EXPECT_TRUE(empty.empty())
      << "Modules with no member types or functions:\n  " << join(empty);
}

// Membership is stored on both sides; PhModuleInfo::addType is the only writer,
// so the two must never disagree.
TEST(ReflectionCoverage, ModuleMembershipIsBidirectional) {
  std::vector<std::string> broken;
  for (PhModuleInfo *module : PhTypeRegistry::allModules()) {
    for (PhTypeInfo *type : module->types()) {
      if (type->module() != module)
        broken.push_back(std::format("{} in {}", type->name(), module->name()));
    }
  }
  EXPECT_TRUE(broken.empty())
      << "Types whose owning module disagrees with the module's list:\n  "
      << join(broken);
}

// Every registered type should carry a usable name; bindings and serialization
// key on it, and a mangled one means the explicit name was never supplied.
TEST(ReflectionCoverage, TypeNamesAreDemangled) {
  std::vector<std::string> mangled;
  for (PhTypeInfo *type : sortedTypes()) {
    const std::string &name = type->name();
    // An Itanium nested name is 'N' followed by the length of the first
    // component, so the digit is what tells `N4Phic...` from `Node3d` -- and
    // with the vendor prefix gone, plenty of real names start with N.
    if (name.empty() || name.starts_with("_Z") ||
        (name.size() > 1 && name[0] == 'N' &&
         std::isdigit(static_cast<unsigned char>(name[1]))))
      mangled.push_back(name.empty() ? "<empty>" : name);
  }
  EXPECT_TRUE(mangled.empty())
      << "Types registered under a mangled or empty name:\n  " << join(mangled);
}

// A constructor's parameter names have to describe what that constructor
// actually does with them.
//
// Nothing checks this at compile time: `.params({...})` is a list of strings
// beside a template argument list, and getting the order wrong is invisible
// from C++. It is not invisible from a script, where the names are the whole
// interface -- a stub says `__init__(self, x, y, z, w)` and an author who
// believes it builds a different value than the one they asked for. That is how
// Quaternionf(0, 0, 0, 1) came back as (0, 0, 1, 0).
//
// So: for every type whose constructor names parameters that are also its
// properties, build one with a distinct number per parameter and read them
// back. The names are true only if each one lands where it says it does.
TEST(ReflectionCoverage, ConstructorParameterNamesSayWhereValuesLand) {
  std::vector<std::string> lying;

  for (PhTypeInfo *type : sortedTypes()) {
    for (const PhConstructorInfo &constructor : type->constructors()) {
      const auto &parameters = constructor.parameters();
      if (parameters.empty())
        continue;

      // Only the constructors this can be asked of: every parameter named
      // after a property that takes a number.
      std::vector<std::string> names;
      bool checkable = true;
      for (const PhParameterInfo &parameter : parameters) {
        const PhPropertyInfo *property =
            parameter.name().empty() ? nullptr
                                     : type->findProperty(parameter.name());
        PhTypeInfo *held = property ? property->type() : nullptr;
        if (!property || property->isReadOnly() ||
            (held != PhTypeRegistry::getType<float>() &&
             held != PhTypeRegistry::getType<double>() &&
             held != PhTypeRegistry::getType<int32_t>() &&
             held != PhTypeRegistry::getType<int64_t>())) {
          checkable = false;
          break;
        }
        names.push_back(parameter.name());
      }
      if (!checkable)
        continue;

      // Distinct, small and exactly representable: 1, 2, 3, ... so a swapped
      // pair cannot look like a rounding difference.
      std::vector<PhVariant> arguments;
      for (size_t i = 0; i < names.size(); ++i)
        arguments.push_back(PhVariant(static_cast<float>(i + 1)));

      const PhVariant built = type->create(arguments);
      void *object = built.objectRef().get();
      if (!object)
        continue; // no such overload after conversion; not this test's business

      for (size_t i = 0; i < names.size(); ++i) {
        const double actual =
            type->getPropertyValue(object, names[i]).toDouble();
        if (actual != static_cast<double>(i + 1))
          lying.push_back(std::format("{}({}): '{}' got {} instead of {}",
                                      type->name(), join(names), names[i],
                                      actual, i + 1));
      }
    }
  }

  EXPECT_TRUE(lying.empty())
      << "Constructor parameters that do not land where they are named:\n  "
      << join(lying);
}
