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

  PhTypeInfo *getType() const;
  void setType(PhTypeInfo *type);

  void setCastFunction(CastFunc *func);
  CastFunc *getCastFunction() const;

  bool isValid() const noexcept;

  void *cast(void *derived) const;
};
