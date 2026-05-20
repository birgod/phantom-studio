#pragma once

#include "PhApi.hpp"
#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>

class PH_API PhObject {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  struct ChangeEvent {
    PhObject *object = nullptr;
    std::string property;
    uint64_t revision = 0;
  };

  using ChangeListener = std::function<void(const ChangeEvent &)>;
  using ChangeListenerId = uint64_t;

  explicit PhObject(int64_t id = -1);
  virtual ~PhObject();

  PhObject(PhObject &&) noexcept;
  PhObject &operator=(PhObject &&) noexcept;
  PhObject(const PhObject &) = delete;
  PhObject &operator=(const PhObject &) = delete;

  int64_t getId() const;
  const std::string &getName() const;
  void setName(const std::string &name);

  bool isEnabled() const;
  void setEnabled(bool enabled);

  uint64_t getChangeRevision() const;
  ChangeListenerId addChangeListener(ChangeListener listener);
  void removeChangeListener(ChangeListenerId id);

protected:
  void notifyChanged(std::string_view property = {});
};
