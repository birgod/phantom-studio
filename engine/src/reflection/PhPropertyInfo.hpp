#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhMetadataHolder.hpp"
#include "reflection/PhVariant.hpp"

#include <functional>
#include <memory>
#include <string>
#include <typeinfo>
#include <vector>

class PhTypeInfo;

struct PH_API PhPropertyResult {
  bool success = false;
  PhVariant value;
  std::string diagnostic;

  static PhPropertyResult ok(PhVariant value = PhVariant());
  static PhPropertyResult fail(std::string diagnostic);
};

class PH_API PhPropertyInfo : public PhMetadataHolder {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPropertyInfo();
  ~PhPropertyInfo();

  PhPropertyInfo(const PhPropertyInfo &other);
  PhPropertyInfo &operator=(const PhPropertyInfo &other);
  PhPropertyInfo(PhPropertyInfo &&) noexcept;
  PhPropertyInfo &operator=(PhPropertyInfo &&) noexcept;

  bool isValid() const noexcept;
  PhVariant getValue(void *object) const;
  bool setValue(void *object, const PhVariant &value);
  PhPropertyResult tryGetValue(void *object) const;
  PhPropertyResult trySetValue(void *object, const PhVariant &value) const;

  const std::string &getName() const;
  void setName(const std::string &name);

  PhTypeInfo *getType() const;
  void setType(PhTypeInfo *type);
  // The declared type's typeid, kept so that a type registered after this
  // property was declared still resolves. Static initialisation order across
  // translation units is unspecified, so a property can be declared before the
  // type it refers to exists.
  void setTypeId(const std::type_info *typeId);
  // Declared as PhVariant: whatever value it is given is its value, a list or
  // an object too.
  bool holdsAnything() const;

  const std::function<PhVariant(void *)> &getGetter() const;
  void setGetter(std::function<PhVariant(void *)> func);

  const std::function<void(void *, const PhVariant &)> &getSetter() const;
  void setSetter(std::function<void(void *, const PhVariant &)> func);

  bool isReadOnly() const;
};
