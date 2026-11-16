#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhMetadataHolder.hpp"
#include "reflection/PhParameterInfo.hpp"

#include <initializer_list>
#include <memory>
#include <optional>
#include <span>
#include <string>
#include <string_view>
#include <typeinfo>
#include <vector>

// Everything a method and a constructor share: a name, a parameter list with
// defaults, and annotations. Bindings describe, argument-match and document
// both through this one interface instead of duplicating the logic per kind.
class PH_API PhCallableInfo : public PhMetadataHolder {
public:
  PhCallableInfo();
  ~PhCallableInfo();

  PhCallableInfo(const PhCallableInfo &other);
  PhCallableInfo &operator=(const PhCallableInfo &other);
  PhCallableInfo(PhCallableInfo &&) noexcept;
  PhCallableInfo &operator=(PhCallableInfo &&) noexcept;

  const std::string &getName() const;
  void setName(std::string name);

  size_t getParameterCount() const;
  // Parameters that must be supplied: total minus the defaulted tail.
  size_t getRequiredParameterCount() const;

  const std::vector<PhParameterInfo> &getParameters() const;
  void setParameters(std::vector<PhParameterInfo> parameters);
  // Names the parameters in order; extra names are ignored.
  void setParameterNames(std::initializer_list<std::string_view> names);

  const std::vector<const std::type_info *> &getParameterTypes() const;
  void setParameterTypes(const std::vector<const std::type_info *> &types);

  const std::vector<PhVariant> &getDefaultArguments() const;
  void setDefaultArguments(const std::vector<PhVariant> &args);

  // Whether an argument can stand for a parameter of this type. Methods and
  // constructors ask here so a call that is accepted by one is accepted by the
  // other.
  static bool acceptsArgument(const PhVariant &value,
                              const std::type_info &parameter);
  // An object of a type derived from `parameter`'s, as the base it is passed
  // as (a PhNode3d where a PhSceneNode is taken): the pointer adjusted along
  // the reflected chain. None when no upcast is needed or possible.
  static std::optional<PhVariant>
  upcastArgument(const PhVariant &value, const std::type_info &parameter);
  // `args` with each derived object upcast to its parameter's type.
  static std::vector<PhVariant>
  adaptArguments(std::span<const PhVariant> args,
                 const std::vector<const std::type_info *> &parameters);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
