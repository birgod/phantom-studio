#include "PhRfidChipDevices.hpp"
#include <PhReflection.hpp>

namespace {

// One registration per reader kind: the same shape, its own name. Every row
// is on the kind itself, since an asset's panel shows its own type's.
template <typename Device> void registerReader(const char *name) {
  PhType<Device>(name)
      .module("RfidChip")
      .template constructor<>()
      .template base_class<PhRfidReaderResource>()
      .type_meta(PhMeta::Category, "Device")
      .method("getReaderListStr",
              static_cast<std::string (Device::*)() const>(
                  &Device::getReaderListStr))
      .property(
          "reader", [](const Device &device) { return device.getReader(); },
          [](Device &device, const std::string &id) { device.setReader(id); })
      .meta("options_method", "getReaderListStr")
      .meta(PhMeta::Description,
            "Which reader. Empty takes the first one found.");
}

} // namespace

PH_REGISTRATION {
  registerReader<PhPort100ReaderResource>("Port100ReaderResource");
  registerReader<PhMfrc522ReaderResource>("Mfrc522ReaderResource");
  registerReader<PhRdm6300ReaderResource>("Rdm6300ReaderResource");
  registerReader<PhPn532ReaderResource>("Pn532ReaderResource");
  registerReader<PhWedgeReaderResource>("WedgeReaderResource");
}
