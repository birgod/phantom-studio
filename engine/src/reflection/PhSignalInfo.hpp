#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhMetadataHolder.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <string_view>
#include <typeinfo>

class PhTypeInfo;

class PH_API PhSignalInfo : public PhMetadataHolder {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSignalInfo();
  ~PhSignalInfo();

  PhSignalInfo(const PhSignalInfo &other);
  PhSignalInfo &operator=(const PhSignalInfo &other);
  PhSignalInfo(PhSignalInfo &&) noexcept;
  PhSignalInfo &operator=(PhSignalInfo &&) noexcept;

  const std::string &getName() const;
  void setName(const std::string &name);

  // Both representations, as on PhParameterInfo.
  const std::type_info *getEventTypeId() const;
  void setEventTypeId(const std::type_info *typeId);
  PhTypeInfo *getEventType() const;

  // connect: object ptr + type-erased callback (const void* = &Event) →
  // ConnectionId
  void setConnect(
      std::function<uint64_t(void *, std::function<void(const void *)>)> fn);

  // disconnect: object ptr + ConnectionId
  void setDisconnect(std::function<void(void *, uint64_t)> fn);

  uint64_t connect(void *object,
                   std::function<void(const void *)> callback) const;
  void disconnect(void *object, uint64_t connectionId) const;
};
