#pragma once

#include "PhApi.hpp"
#include <functional>
#include <memory>

class PhTypeInfo;

class PH_API PhBaseClassInfo {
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

  void setCastFunction(std::function<void *(void *)> func);
  std::function<void *(void *)> getCastFunction() const;

  bool isValid() const noexcept;

  void *cast(void *derived) const;
};
