#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhMetadataHolder.hpp"
#include "reflection/PhVariant.hpp"

#include <functional>
#include <memory>
#include <string>
#include <typeinfo>
#include <vector>

class PhEnumInfo;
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

  const std::string &name() const;
  void setName(const std::string &name);

  PhTypeInfo *type() const;
  void setType(PhTypeInfo *type);
  // The declared type's typeid, kept so that a type registered after this
  // property was declared still resolves. Static initialisation order across
  // translation units is unspecified, so a property can be declared before the
  // type it refers to exists.
  void setTypeId(const std::type_info *typeId);
  // Declared as PhVariant: whatever value it is given is its value, a list or
  // an object too.
  bool holdsAnything() const;

  // What the property refers to, when it is a reference to a PhObject (PhRef):
  // saved by id, picked in the panel. Null when it is not one, which a
  // read-only T* is not either: it lends the object.
  PhTypeInfo *refType() const;
  // The same for a list or a map of references: what each element refers to.
  PhTypeInfo *elementRefType() const;
  // The enum it holds a value of, or null.
  PhEnumInfo *enumInfo() const;

  void setReference(bool reference);
  // For a container that does not say what it holds: a script's is one type
  // whatever its elements are.
  void setElementRefType(PhTypeInfo *type);

  const std::function<PhVariant(void *)> &getter() const;
  void setGetter(std::function<PhVariant(void *)> func);

  // Writes a value to an object. False when the value is not one the property
  // takes, and the object is as it was.
  using Setter = std::function<bool(void *, const PhVariant &)>;
  const Setter &setter() const;
  void setSetter(Setter func);

  bool isReadOnly() const;
};
