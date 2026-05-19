#pragma once

#include "PhApi.hpp"
#include <functional>
#include <memory>
#include <string>
#include <vector>

class PhVariant;
class PhTypeInfo;

class PH_API PhPropertyInfo {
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

  const std::string &getName() const;
  void setName(const std::string &name);

  PhTypeInfo *getType() const;
  void setType(PhTypeInfo *type);

  const std::function<PhVariant(void *)> &getGetter() const;
  void setGetter(std::function<PhVariant(void *)> func);

  const std::function<void(void *, const PhVariant &)> &getSetter() const;
  void setSetter(std::function<void(void *, const PhVariant &)> func);

  bool isReadOnly() const;

  void addMetadata(std::string_view key, const PhVariant &value);
  PhVariant getMetadata(std::string_view key) const;
  bool hasMetadata(std::string_view key) const;
  std::vector<std::string> getMetadataKeys() const;
};
