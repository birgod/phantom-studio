#include "PhContainerInfo.hpp"
#include "PhModuleInfo.hpp"
#include "PhParameterInfo.hpp"
#include "PhReflection.hpp"
#include "PhTypeTraits.hpp"
#include <cstdint>
#include <string>

// The built-in value types: C++ primitives plus PhVariant.
//
// Primitives need registry entries like everything else. Without them
// PhPropertyInfo::getType() is null for every bool / int / float / string
// property -- the majority of all properties -- and consumers have to guess
// from a missing pointer what the property actually is.
//
// They are registered under their demangled name ("int", "float", ...), which
// is the name bindings already fell back to, so nothing observes a change other
// than the pointer no longer being null. Kind is Primitive, so binding layers
// that enumerate types can skip them.
namespace {

template <typename T> void registerPrimitive() {
  PhTypeInfo *type =
      PhTypeRegistry::registerType<T>(PhTypeTraits::typeNameOf<T>());
  type->setSize(sizeof(T));
  type->setAlignment(alignof(T));
  type->setCopyConstructible(std::is_copy_constructible_v<T>);
  type->setMoveConstructible(std::is_move_constructible_v<T>);
}

} // namespace

PH_REGISTRATION {
  registerPrimitive<bool>();
  registerPrimitive<int8_t>();
  registerPrimitive<int16_t>();
  registerPrimitive<int32_t>();
  registerPrimitive<int64_t>();
  registerPrimitive<uint8_t>();
  registerPrimitive<uint16_t>();
  registerPrimitive<uint32_t>();
  registerPrimitive<uint64_t>();
  registerPrimitive<float>();
  registerPrimitive<double>();
  registerPrimitive<std::string>();

  // PhVariant is the dynamic value type, so properties declared as one are
  // deliberately untyped rather than unresolved. It is registered opaquely:
  // its content is inspected through PhVariant itself, not through reflection.
  PhTypeInfo *variantType =
      PhTypeRegistry::registerType<PhVariant>("PhVariant");
  variantType->setSize(sizeof(PhVariant));
  PhTypeRegistry::registerModule("Core")->addType(variantType);
}

PH_REGISTRATION {
  // Reflection describing itself: bindings that enumerate types need to name
  // what a kind or a container is.
  PhEnum<PhTypeKind>("PhTypeKind")
      .module("Reflection")
      .value("Primitive", PhTypeKind::Primitive)
      .value("Class", PhTypeKind::Class)
      .value("Enum", PhTypeKind::Enum)
      .value("Container", PhTypeKind::Container);

  PhEnum<PhContainerType>("PhContainerType")
      .module("Reflection")
      .value("Sequential", PhContainerType::Sequential)
      .value("Associative", PhContainerType::Associative)
      .value("Set", PhContainerType::Set);

  PhEnum<PhParameterDirection>("PhParameterDirection")
      .module("Reflection")
      .value("In", PhParameterDirection::In)
      .value("Out", PhParameterDirection::Out)
      .value("InOut", PhParameterDirection::InOut);
}
