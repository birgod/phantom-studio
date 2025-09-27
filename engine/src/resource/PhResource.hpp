#pragma once

#include "PhApi.hpp"
#include "PhObject.hpp"
#include <memory>
#include <string>

class PH_API PhResource : public PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhResource();
  ~PhResource() override;

  // Move semantics (resources can be moved)
  PhResource(PhResource &&) noexcept;
  PhResource &operator=(PhResource &&) noexcept;

  // Delete copy (resources shouldn't be copied by default)
  PhResource(const PhResource &) = delete;
  PhResource &operator=(const PhResource &) = delete;

  // --- Resource Management ---
  // Future API expansion
  void setPath(const std::string &path);
  const std::string &getPath() const;

  bool isLoaded() const;
  void setLoaded(bool loaded);

  size_t getSize() const;
  void setSize(size_t size);
};
