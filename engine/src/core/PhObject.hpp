#pragma once

#include "PhApi.hpp"
#include "PhRef.hpp"
#include "PhSignal.hpp"
#include "PhVariant.hpp"
#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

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
  std::string getTypeName() const;
  bool isA(const std::string &typeName) const;
  std::vector<std::string> getPropertyNames() const;
  std::vector<std::string> getMethodNames() const;
  bool hasProperty(const std::string &name) const;
  bool hasMethod(const std::string &name) const;
  std::string getPropertyTypeName(const std::string &name) const;
  std::string getMethodReturnTypeName(const std::string &name) const;
  std::vector<std::string>
  getMethodParameterNames(const std::string &name) const;
  std::vector<std::string>
  getMethodParameterTypeNames(const std::string &name) const;
  PhVariant getProperty(const std::string &name) const;
  bool setProperty(const std::string &name, const PhVariant &value);
  PhVariant invoke(const std::string &name,
                   const std::vector<PhVariant> &args = {});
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
