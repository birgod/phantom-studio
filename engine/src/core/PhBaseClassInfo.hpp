#pragma once

#include "PhApi.hpp"
#include <cstddef>
#include <functional>
#include <memory>

class PhTypeInfo;

class PH_API PhBaseClassInfo {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // Constructors & Destructor
  PhBaseClassInfo();
  ~PhBaseClassInfo();

  // Move semantics (needed for vector storage)
  PhBaseClassInfo(PhBaseClassInfo &&) noexcept;
  PhBaseClassInfo &operator=(PhBaseClassInfo &&) noexcept;

  // Copy semantics
  PhBaseClassInfo(const PhBaseClassInfo &);
  PhBaseClassInfo &operator=(const PhBaseClassInfo &);

  // Accessors
  PhTypeInfo *getType() const;
  void setType(PhTypeInfo *type);

  void setCastFunction(std::function<void *(void *)> func);
  std::function<void *(void *)> getCastFunction() const;

  size_t getOffset() const;
  void setOffset(size_t offset);

  bool isValid() const noexcept;

  // Direct cast helper
  void *cast(void *derived) const;
};
