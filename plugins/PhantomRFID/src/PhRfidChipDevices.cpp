#include "PhRfidChipDevices.hpp"

#include <device/pin/PhPinAccess.hpp>
#include <reflection/PhReflection.hpp>
#include "PhMfrc522Reader.hpp"

// ── MFRC522 ──────────────────────────────────────────────────────────────

PhMfrc522ReaderResource::PhMfrc522ReaderResource() = default;

PhMfrc522ReaderResource::~PhMfrc522ReaderResource() { stopDriver(); }

PhRef<PhSensorSourceResource> PhMfrc522ReaderResource::getHeader() const {
  return _header.shared();
}

void PhMfrc522ReaderResource::setHeader(PhRef<PhSensorSourceResource> header) {
  if (_header.shared() == header.shared())
    return;
  _header = header.shared(); // the claim moves with it while in use
  {
    std::lock_guard<std::mutex> lock(_mutex);
    _pins = _header ? _header->findService<PhPinAccess>() : nullptr;
  }
  restartDriver();
  notifyPropertyChanged("header");
}

int PhMfrc522ReaderResource::getBus() const {
  std::lock_guard<std::mutex> lock(_mutex);
  return _bus;
}

void PhMfrc522ReaderResource::setBus(int bus) {
  {
    std::lock_guard<std::mutex> lock(_mutex);
    if (_bus == bus)
      return;
    _bus = bus;
  }
  restartDriver();
  notifyPropertyChanged("bus");
}

int PhMfrc522ReaderResource::getChipSelect() const {
  std::lock_guard<std::mutex> lock(_mutex);
  return _chipSelect;
}

void PhMfrc522ReaderResource::setChipSelect(int chipSelect) {
  {
    std::lock_guard<std::mutex> lock(_mutex);
    if (_chipSelect == chipSelect)
      return;
    _chipSelect = chipSelect;
  }
  restartDriver();
  notifyPropertyChanged("chipSelect");
}

std::unique_ptr<PhRfidReader> PhMfrc522ReaderResource::openReader() {
  std::shared_ptr<PhPinAccess> pins;
  int bus, chipSelect;
  {
    std::lock_guard<std::mutex> lock(_mutex);
    pins = _pins;
    bus = _bus;
    chipSelect = _chipSelect;
  }
  if (!pins)
    return nullptr;
  auto spi = std::make_unique<PhSpiMfrc522Bus>(pins, bus, chipSelect);
  if (!spi->isOpen())
    return nullptr;
  auto reader = std::make_unique<PhMfrc522Reader>(std::move(spi));
  if (!reader->open())
    return nullptr; // nothing answered on that bus
  return reader;
}

void PhMfrc522ReaderResource::onEnable() {
  // The header first: the reader thread claims its bus as soon as it starts.
  PhRfidChipReaderBase::onEnable();
}

void PhMfrc522ReaderResource::onDisable() {
  PhRfidChipReaderBase::onDisable(); // the thread lets go of the bus first
}

namespace {

// One registration per finder-backed kind: the same shape, its own name. Every
// row is on the kind itself, since an asset's panel shows its own type's.
template <typename Device> void registerReader(const char *name) {
  PhType<Device>(name)
      .module("RFID")
      .template constructor<>()
      .template base_class<PhRfidReaderResource>()
      .type_meta(PhMeta::Category, "Device")
      .method("getReaderListStr", static_cast<std::string (Device::*)() const>(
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
  registerReader<PhRdm6300ReaderResource>("Rdm6300ReaderResource");
  registerReader<PhPn532ReaderResource>("Pn532ReaderResource");
  registerReader<PhWedgeReaderResource>("WedgeReaderResource");

  PhType<PhMfrc522ReaderResource>("Mfrc522ReaderResource")
      .module("RFID")
      .constructor<>()
      .base_class<PhRfidReaderResource>()
      .type_meta(PhMeta::Category, "Device")
      .property("header", &PhMfrc522ReaderResource::getHeader,
                &PhMfrc522ReaderResource::setHeader)
      .meta(PhMeta::Description,
            "The pin header the board is wired to: a device that offers pins.")
      .property("bus", &PhMfrc522ReaderResource::getBus,
                &PhMfrc522ReaderResource::setBus)
      .meta(PhMeta::Description, "SPI bus on the header (spidev<bus>.<cs>).")
      .property("chipSelect", &PhMfrc522ReaderResource::getChipSelect,
                &PhMfrc522ReaderResource::setChipSelect);
}
