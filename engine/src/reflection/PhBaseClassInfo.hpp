#pragma once

#include "reflection/PhApi.hpp"

#include <memory>

class PhTypeInfo;

class PH_API PhBaseClassInfo {
public:
  using CastFunc = void *(void *);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhBaseClassInfo();
  ~PhBaseClassInfo();

  PhBaseClassInfo(PhBaseClassInfo &&) noexcept;
  PhBaseClassInfo &operator=(PhBaseClassInfo &&) noexcept;

  PhBaseClassInfo(const PhBaseClassInfo &);
  PhBaseClassInfo &operator=(const PhBaseClassInfo &);

  PhTypeInfo *type() const;
  void setType(PhTypeInfo *type);

  void setCastFunction(CastFunc *func);
  CastFunc *castFunction() const;

  bool isValid() const noexcept;

  void *cast(void *derived) const;
};
