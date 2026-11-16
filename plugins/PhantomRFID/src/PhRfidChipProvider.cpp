#include "PhRfidChipProvider.hpp"

#include <PhEngine.hpp>
#include <core/PhLog.hpp>
#include <serial/PhSerialServer.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhKeyboardWedge.hpp"
#include "PhPn532.hpp"
#include "PhPort100Reader.hpp"
#include "PhRdm6300.hpp"
#include "PhRfidChipSettings.hpp"

#include <algorithm>

std::string PhPort100Provider::name() const { return kName; }

std::vector<PhRfidReaderInfo> PhPort100Provider::listReaders() const {
  std::vector<PhRfidReaderInfo> readers;
  for (const PhPort100Device &device : PhPort100Transport::enumerate()) {
    PhRfidReaderInfo info;
    info.id = device.id();
    // Both names in the dropdown: with fifteen identical readers, the serial
    // and the socket are the only things that tell them apart.
    info.name = device.product;
    if (!device.serial.empty())
      info.name += " #" + device.serial;
    if (!device.port.empty())
      info.name += " (USB " + device.port + ")";
    readers.push_back(std::move(info));
  }
  return readers;
}

std::unique_ptr<PhRfidReader>
PhPort100Provider::openReader(const std::string &id) {
  for (const PhPort100Device &device : PhPort100Transport::enumerate()) {
    if (!device.isNamedBy(id))
      continue;
    auto reader = std::make_unique<PhPort100Reader>(device);
    if (!reader->open())
      return nullptr;
    return reader;
  }
  return nullptr;
}

// ── RDM6300 ──────────────────────────────────────────────────────────────

std::string PhRdm6300Provider::name() const { return kName; }

std::vector<PhRfidReaderInfo> PhRdm6300Provider::listReaders() const {
  std::vector<PhRfidReaderInfo> readers;
  const PhRfidChipSettings *settings =
      PhSettingsServer::section<PhRfidChipSettings>();
  if (!settings)
    return readers;
  for (const std::string &port : settings->rdm6300Ports) {
    if (port.empty())
      continue;
    PhRfidReaderInfo info;
    info.id = port;
    info.name = "RDM6300 on " + port;
    readers.push_back(std::move(info));
  }
  return readers;
}

std::unique_ptr<PhRfidReader>
PhRdm6300Provider::openReader(const std::string &id) {
  if (id.empty())
    return nullptr;
  auto *serial = PhEngine::getInstance().findSubsystem<PhSerialServer>();
  if (!serial)
    return nullptr;

  // Any path, declared or not: the reader field is editable, and a port typed
  // into it is as good an answer as one from the settings.
  auto source = std::make_unique<PhSerialRdm6300Source>(*serial, id);
  if (!source->open())
    return nullptr;
  return std::make_unique<PhRdm6300Reader>(std::move(source));
}

// ── PN532 ────────────────────────────────────────────────────────────────

namespace {

// Open a declared port and ask the chip who it is. Returns an empty string
// when nothing on the other end is a PN532.
std::string probePn532(PhSerialServer &serial, const std::string &port) {
  PhSerialPn532Transport transport(serial, port);
  if (!transport.open())
    return {};
  PhPn532 chip(transport);
  return chip.firmwareVersion();
}

} // namespace

struct PhPn532Provider::Probe {
  std::vector<PhRfidReaderInfo> readers;
};

std::string PhPn532Provider::name() const { return kName; }

void PhPn532Provider::probeOnce() const {
  if (_probe)
    return;
  _probe = std::make_shared<Probe>();

  const PhRfidChipSettings *settings =
      PhSettingsServer::section<PhRfidChipSettings>();
  auto *serial = PhEngine::getInstance().findSubsystem<PhSerialServer>();
  if (!settings || !serial)
    return;

  for (const std::string &port : settings->pn532Ports) {
    if (port.empty())
      continue;
    // ⚠️ Asked once and remembered. A serial port cannot be shared between two
    // conversations -- both would read each other's frames -- so probing every
    // time the dropdown opens would interfere with a reader already running.
    const std::string version = probePn532(*serial, port);
    if (version.empty()) {
      PH_LOG_WARN("pn532: nothing answered on {}", port);
      continue;
    }
    PhRfidReaderInfo info;
    info.id = port;
    info.name = "PN532 on " + port;
    _probe->readers.push_back(std::move(info));
    PH_LOG_INFO("pn532: found firmware {} on {}", version, port);
  }
}

void PhPn532Provider::rescan() { _probe.reset(); }

std::vector<PhRfidReaderInfo> PhPn532Provider::listReaders() const {
  probeOnce();
  return _probe->readers;
}

std::unique_ptr<PhRfidReader>
PhPn532Provider::openReader(const std::string &id) {
  if (id.empty())
    return nullptr;
  auto *serial = PhEngine::getInstance().findSubsystem<PhSerialServer>();
  if (!serial)
    return nullptr;
  auto transport = std::make_unique<PhSerialPn532Transport>(*serial, id);
  if (!transport->open())
    return nullptr;
  auto reader = std::make_unique<PhPn532Reader>(std::move(transport));
  if (!reader->open())
    return nullptr;
  return reader;
}

// ── Keyboard wedge ───────────────────────────────────────────────────────

std::string PhWedgeProvider::name() const { return kName; }

std::vector<PhRfidReaderInfo> PhWedgeProvider::listReaders() const {
  std::vector<PhRfidReaderInfo> readers;
  // Enumerating costs nothing here -- reading a device name is not opening it,
  // so unlike the SPI and serial probes this can be asked every time.
  for (const PhWedgeCandidate &candidate : phFindWedgeCandidates()) {
    PhRfidReaderInfo info;
    info.id = candidate.path;
    info.name = candidate.name;
    readers.push_back(std::move(info));
  }

  const PhRfidChipSettings *settings =
      PhSettingsServer::section<PhRfidChipSettings>();
  if (!settings)
    return readers;
  for (const std::string &path : settings->wedgeDevices) {
    if (path.empty())
      continue;
    const bool alreadyFound =
        std::any_of(readers.begin(), readers.end(),
                    [&](const PhRfidReaderInfo &r) { return r.id == path; });
    if (alreadyFound)
      continue;
    PhRfidReaderInfo info;
    info.id = path;
    info.name = "Keyboard reader on " + path;
    readers.push_back(std::move(info));
  }
  return readers;
}

std::unique_ptr<PhRfidReader>
PhWedgeProvider::openReader(const std::string &id) {
  if (id.empty())
    return nullptr;
  auto source = std::make_unique<PhEvdevWedgeSource>(id);
  if (!source->open())
    return nullptr;
  PH_LOG_INFO("wedge: {} is now held exclusively; its keystrokes no longer "
              "reach the desktop",
              id);
  return std::make_unique<PhWedgeReader>(std::move(source));
}
