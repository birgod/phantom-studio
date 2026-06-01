#pragma once

#include "PhApi.hpp"
#include "PhRef.hpp"
#include "PhSignal.hpp"
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>

class PhObject;

struct PH_API PhPropertyChangeEvent {
  PhObject *object = nullptr;
  std::string propertyPath;
  uint64_t revision = 0;
};

class PH_API PhObject {
public:
  using PropertyChangeCallback = PhSignal<PhPropertyChangeEvent>::Callback;
  using PropertyChangeConnectionId =
      PhSignal<PhPropertyChangeEvent>::ConnectionId;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhObject();
  explicit PhObject(std::string id);
  virtual ~PhObject();

  PhObject(PhObject &&) noexcept;
  PhObject &operator=(PhObject &&) noexcept;
  PhObject(const PhObject &) = delete;
  PhObject &operator=(const PhObject &) = delete;

  const std::string &getId() const;
  void setId(std::string id);

  int64_t getRuntimeId() const;
  const std::string &getName() const;
  void setName(const std::string &name);

  uint64_t getPropertyRevision() const;
  PropertyChangeConnectionId onPropertyChanged(PropertyChangeCallback callback);
  void disconnectPropertyChanged(PropertyChangeConnectionId id);

  template <typename T = PhObject> PhWeakRef<T> makeWeakRef() const {
    return PhWeakRef<T>(_weakCtrl());
  }

protected:
  void notifyPropertyChanged(std::string_view property = {});

private:
  std::weak_ptr<std::atomic<PhObject *>> _weakCtrl() const;
};
