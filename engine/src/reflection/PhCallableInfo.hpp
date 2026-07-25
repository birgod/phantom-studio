#pragma once

#include "PhApi.hpp"
#include "PhMetadataHolder.hpp"
#include "PhParameterInfo.hpp"
#include <memory>
#include <string>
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

  const std::vector<const std::type_info *> &getParameterTypes() const;
  void setParameterTypes(const std::vector<const std::type_info *> &types);

  const std::vector<PhVariant> &getDefaultArguments() const;
  void setDefaultArguments(const std::vector<PhVariant> &args);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
