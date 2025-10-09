#include "PhGpuHandle.hpp"
#include "PhReflection.hpp"

PH_REGISTRATION {
  PhType<PhGpuHandle>("PhGpuHandle")
      .constructor<>()
      .constructor<uint64_t>()
      .readonly_property("id", &PhGpuHandle::id)
      .readonly_property("valid", &PhGpuHandle::isValid)
      .metadata("description", "Lightweight GPU resource handle");

  PhEnum<PhGpuResourceState>("PhGpuResourceState")
      .value("Pending", PhGpuResourceState::Pending)
      .value("Ready", PhGpuResourceState::Ready)
      .value("Invalid", PhGpuResourceState::Invalid);
}
