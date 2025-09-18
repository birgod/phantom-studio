#pragma once

#include "PhClassInfo.hpp"
#include "PhVariant.hpp"
#include <string_view>
#include <unordered_map>

class PhClass {
public:
  virtual std::string_view getClassName() const = 0;

  void addProperty(const std::string &key, PhVariant *value);
  const PhVariant *getProperty(const std::string &key) const;

private:
  std::unordered_map<std::string, PhVariant *> _properties;
};

#define PH_CLASS(ClassName, BaseClassName)                                     \
public:                                                                        \
  /** Returns the static PhClassInfo structure for this class type. */         \
  static PhClassInfo *StaticClassInfo();                                       \
                                                                               \
  /** Returns the string name of this class. Overrides PhObject. */            \
  std::string_view getClassName() const override { return #ClassName; }        \
                                                                               \
private:                                                                       \
  /* A static helper struct whose constructor performs the registration. */    \
  static struct Registrar {                                                    \
    Registrar();                                                               \
  } _registrar;

#define PH_PROPERTY(type, name, defaultValue)                                  \
private:                                                                       \
  PhVariant _##name{defaultValue};                                             \
                                                                               \
public:                                                                        \
  type get##name() const { return _##name.getValue<type>(); }                  \
  void set##name(type value) { _##name = value; }                              \
                                                                               \
private:                                                                       \
  struct Initializer_##name {                                                  \
    Initializer_##name(PhObject *obj, PhVariant *prop_ptr) {                   \
      obj->addProperty(#name, prop_ptr);                                       \
    }                                                                          \
  };                                                                           \
  Initializer_##name _initializer_##name = Initializer_##name(this, &_##name);
