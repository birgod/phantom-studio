#include "PhRfidChipProvider.hpp"
#include "PhPort100Reader.hpp"

std::string PhPort100Provider::name() const { return kName; }

std::vector<PhRfidReaderInfo> PhPort100Provider::listReaders() const {
  std::vector<PhRfidReaderInfo> readers;
  for (const PhPort100Device &device : PhPort100Transport::enumerate()) {
    PhRfidReaderInfo info;
    info.id = device.id();
    info.name = device.product;
    readers.push_back(std::move(info));
  }
  return readers;
}

std::unique_ptr<PhRfidReader>
PhPort100Provider::openReader(const std::string &id) {
  for (const PhPort100Device &device : PhPort100Transport::enumerate()) {
    if (device.id() != id)
      continue;
    auto reader = std::make_unique<PhPort100Reader>(device);
    if (!reader->open())
      return nullptr;
    return reader;
  }
  return nullptr;
}
