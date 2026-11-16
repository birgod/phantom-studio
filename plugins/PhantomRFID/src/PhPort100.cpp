#include "PhPort100.hpp"

#include <core/PhLog.hpp>

#include <cstdio>
#include <map>

#include <libusb.h>

namespace {

constexpr uint16_t kSonyVendor = 0x054C;
// RC-S380/P and RC-S380/S. Both are Port-100; the suffix is the casing.
constexpr uint16_t kPort100Products[] = {0x06C1, 0x06C3};

bool isPort100(uint16_t vendorId, uint16_t productId) {
  if (vendorId != kSonyVendor)
    return false;
  for (uint16_t candidate : kPort100Products)
    if (productId == candidate)
      return true;
  return false;
}

std::string hex16(uint16_t value) {
  static constexpr char kDigits[] = "0123456789abcdef";
  std::string out(4, '0');
  for (int i = 3; i >= 0; --i) {
    out[static_cast<size_t>(i)] = kDigits[value & 0x0F];
    value >>= 4;
  }
  return out;
}

// The frame the chip expects around a command payload.
std::string wrapFrame(const std::string &payload) {
  const size_t length = payload.size();
  std::string frame;
  frame += '\x00';
  frame += '\x00';
  frame += '\xFF';
  frame += '\xFF';
  frame += '\xFF';
  const uint8_t lengthLow = static_cast<uint8_t>(length & 0xFF);
  const uint8_t lengthHigh = static_cast<uint8_t>((length >> 8) & 0xFF);
  frame += static_cast<char>(lengthLow);
  frame += static_cast<char>(lengthHigh);
  frame += static_cast<char>((256 - ((lengthLow + lengthHigh) % 256)) % 256);
  frame += payload;
  int sum = 0;
  for (unsigned char byte : payload)
    sum += byte;
  frame += static_cast<char>((256 - (sum % 256)) % 256);
  frame += '\x00';
  return frame;
}

const std::string &ackFrame() {
  static const std::string kAck("\x00\x00\xFF\x00\xFF\x00", 6);
  return kAck;
}

bool isAck(const std::string &frame) { return frame == ackFrame(); }

// Payload of a data frame, or empty when this is not one.
std::string framePayload(const std::string &frame) {
  if (frame.size() < 9 || frame.compare(0, 3, "\x00\x00\xFF", 3) != 0)
    return {};
  if (static_cast<unsigned char>(frame[3]) != 0xFF ||
      static_cast<unsigned char>(frame[4]) != 0xFF)
    return {};
  const size_t length =
      static_cast<size_t>(static_cast<unsigned char>(frame[5])) |
      (static_cast<size_t>(static_cast<unsigned char>(frame[6])) << 8);
  if (frame.size() < 8 + length)
    return {};
  return frame.substr(8, length);
}

} // namespace

std::string PhPort100Device::id() const {
  if (serial.empty())
    return portId();
  return hex16(vendorId) + ":" + hex16(productId) + "/" + serial;
}

std::string PhPort100Device::portId() const {
  return hex16(vendorId) + ":" + hex16(productId) + "@" + port;
}

bool PhPort100Device::isNamedBy(const std::string &name) const {
  return !name.empty() && (name == id() || (!port.empty() && name == portId()));
}

void phPort100DropSharedSerials(std::vector<PhPort100Device> &devices) {
  std::map<std::string, int> count;
  for (const PhPort100Device &device : devices)
    if (!device.serial.empty())
      ++count[device.serial];
  for (PhPort100Device &device : devices)
    if (!device.serial.empty() && count[device.serial] > 1)
      device.serial.clear();
}

// ── Transport ────────────────────────────────────────────────────────────

struct PhPort100Transport::Impl {
  libusb_context *context = nullptr;
  libusb_device_handle *handle = nullptr;
  uint8_t inEndpoint = 0;
  uint8_t outEndpoint = 0;
  int outPacketSize = 64;
  bool claimed = false;
};

PhPort100Transport::PhPort100Transport() : _impl(std::make_unique<Impl>()) {}

PhPort100Transport::~PhPort100Transport() { close(); }

std::vector<PhPort100Device> PhPort100Transport::enumerate() {
  std::vector<PhPort100Device> found;
  libusb_context *context = nullptr;
  if (libusb_init(&context) != 0)
    return found;

  libusb_device **list = nullptr;
  const ssize_t count = libusb_get_device_list(context, &list);
  for (ssize_t i = 0; i < count; ++i) {
    libusb_device_descriptor descriptor{};
    if (libusb_get_device_descriptor(list[i], &descriptor) != 0)
      continue;
    if (!isPort100(descriptor.idVendor, descriptor.idProduct))
      continue;

    PhPort100Device device;
    device.vendorId = descriptor.idVendor;
    device.productId = descriptor.idProduct;
    device.bus = libusb_get_bus_number(list[i]);
    device.address = libusb_get_device_address(list[i]);
    device.product = "Sony RC-S380";

    uint8_t ports[8] = {};
    const int depth = libusb_get_port_numbers(list[i], ports, sizeof(ports));
    if (depth > 0) {
      device.port = std::to_string(static_cast<int>(device.bus)) + "-";
      for (int p = 0; p < depth; ++p)
        device.port +=
            (p ? "." : "") + std::to_string(static_cast<int>(ports[p]));
    }

    // The strings need the device open, which needs permission we may not
    // have. Without them the reader still appears, under its model name and
    // named by its port.
    libusb_device_handle *handle = nullptr;
    if (libusb_open(list[i], &handle) == 0) {
      unsigned char text[128] = {};
      if (libusb_get_string_descriptor_ascii(handle, descriptor.iProduct, text,
                                             sizeof(text)) > 0)
        device.product = reinterpret_cast<const char *>(text);
      if (descriptor.iSerialNumber != 0 &&
          libusb_get_string_descriptor_ascii(handle, descriptor.iSerialNumber,
                                             text, sizeof(text)) > 0)
        device.serial = reinterpret_cast<const char *>(text);
      libusb_close(handle);
    }
    found.push_back(std::move(device));
  }

  if (list)
    libusb_free_device_list(list, 1);
  libusb_exit(context);
  phPort100DropSharedSerials(found);
  return found;
}

bool PhPort100Transport::open(const PhPort100Device &device) {
  close();
  if (libusb_init(&_impl->context) != 0) {
    _impl->context = nullptr;
    return false;
  }

  libusb_device **list = nullptr;
  const ssize_t count = libusb_get_device_list(_impl->context, &list);
  libusb_device *target = nullptr;
  for (ssize_t i = 0; i < count; ++i) {
    if (libusb_get_bus_number(list[i]) == device.bus &&
        libusb_get_device_address(list[i]) == device.address) {
      target = list[i];
      break;
    }
  }

  bool ok = false;
  if (target && libusb_open(target, &_impl->handle) == 0) {
    // The kernel may have bound its own NFC driver (port100) to this device.
    libusb_set_auto_detach_kernel_driver(_impl->handle, 1);
    const int claim = libusb_claim_interface(_impl->handle, 0);
    if (claim != 0) {
      // Worth naming: LIBUSB_ERROR_BUSY means another process -- very often
      // this application's own editor -- already has the reader, and no amount
      // of looking at the driver will explain it.
      PH_LOG_WARN("port100: cannot claim {}: {}", device.id(),
                  libusb_error_name(claim));
    }
    if (claim == 0) {
      _impl->claimed = true;

      libusb_config_descriptor *config = nullptr;
      if (libusb_get_active_config_descriptor(target, &config) == 0 &&
          config->bNumInterfaces > 0) {
        const libusb_interface_descriptor &interface =
            config->interface[0].altsetting[0];
        for (uint8_t e = 0; e < interface.bNumEndpoints; ++e) {
          const libusb_endpoint_descriptor &endpoint = interface.endpoint[e];
          if ((endpoint.bmAttributes & LIBUSB_TRANSFER_TYPE_MASK) !=
              LIBUSB_TRANSFER_TYPE_BULK)
            continue;
          if (endpoint.bEndpointAddress & LIBUSB_ENDPOINT_IN) {
            if (_impl->inEndpoint == 0)
              _impl->inEndpoint = endpoint.bEndpointAddress;
          } else if (_impl->outEndpoint == 0) {
            _impl->outEndpoint = endpoint.bEndpointAddress;
            _impl->outPacketSize = endpoint.wMaxPacketSize;
          }
        }
        libusb_free_config_descriptor(config);
      }
      ok = _impl->inEndpoint != 0 && _impl->outEndpoint != 0;
    }
  }

  if (list)
    libusb_free_device_list(list, 1);
  if (!ok)
    close();
  return ok;
}

void PhPort100Transport::close() {
  if (_impl->handle) {
    if (_impl->claimed)
      libusb_release_interface(_impl->handle, 0);
    libusb_close(_impl->handle);
    _impl->handle = nullptr;
  }
  if (_impl->context) {
    libusb_exit(_impl->context);
    _impl->context = nullptr;
  }
  _impl->claimed = false;
  _impl->inEndpoint = 0;
  _impl->outEndpoint = 0;
}

bool PhPort100Transport::isOpen() const { return _impl->handle != nullptr; }

bool PhPort100Transport::write(const std::string &frame,
                               std::chrono::milliseconds timeout) {
  if (!_impl->handle)
    return false;
  int transferred = 0;
  const int result = libusb_bulk_transfer(
      _impl->handle, _impl->outEndpoint,
      reinterpret_cast<unsigned char *>(const_cast<char *>(frame.data())),
      static_cast<int>(frame.size()), &transferred,
      static_cast<unsigned int>(timeout.count()));
  if (result != 0 || transferred != static_cast<int>(frame.size()))
    return false;

  // ⚠️ A frame that fills the last packet exactly needs a zero-length packet
  // after it, or the device keeps waiting for more. USB has no other way to
  // say "that was the end".
  if (_impl->outPacketSize > 0 &&
      frame.size() % static_cast<size_t>(_impl->outPacketSize) == 0) {
    int none = 0;
    libusb_bulk_transfer(_impl->handle, _impl->outEndpoint, nullptr, 0, &none,
                         static_cast<unsigned int>(timeout.count()));
  }
  return true;
}

bool PhPort100Transport::read(std::string &frame,
                              std::chrono::milliseconds timeout) {
  if (!_impl->handle)
    return false;
  unsigned char buffer[512];
  int transferred = 0;
  const int result = libusb_bulk_transfer(
      _impl->handle, _impl->inEndpoint, buffer, sizeof(buffer), &transferred,
      static_cast<unsigned int>(timeout.count()));
  if (result != 0 || transferred <= 0)
    return false;
  frame.assign(reinterpret_cast<char *>(buffer),
               static_cast<size_t>(transferred));
  return true;
}

// ── Chipset ──────────────────────────────────────────────────────────────

namespace {
constexpr uint8_t kCmdInSetRf = 0x00;
constexpr uint8_t kCmdInSetProtocol = 0x02;
constexpr uint8_t kCmdInCommRf = 0x04;
constexpr uint8_t kCmdSwitchRf = 0x06;
constexpr uint8_t kCmdGetFirmwareVersion = 0x20;
constexpr uint8_t kCmdSetCommandType = 0x2A;

constexpr auto kCommandTimeout = std::chrono::milliseconds(1000);
} // namespace

PhPort100Chipset::PhPort100Chipset(PhPort100Transport &transport)
    : _transport(transport) {}

bool PhPort100Chipset::sendCommand(uint8_t code, const std::string &data,
                                   std::string &out) {
  std::string payload;
  payload += '\xD6';
  payload += static_cast<char>(code);
  payload += data;
  if (!_transport.write(wrapFrame(payload), kCommandTimeout))
    return false;

  std::string reply;
  if (!_transport.read(reply, kCommandTimeout) || !isAck(reply))
    return false;
  if (!_transport.read(reply, kCommandTimeout))
    return false;

  const std::string response = framePayload(reply);
  // D7 <cmd+1> is the chip answering the command that was asked; anything else
  // means the stream is out of step and the bytes are not ours to read.
  if (response.size() < 2 || static_cast<unsigned char>(response[0]) != 0xD7 ||
      static_cast<unsigned char>(response[1]) != code + 1)
    return false;
  out = response.substr(2);
  return true;
}

bool PhPort100Chipset::initialize() {
  // A bare ACK is a soft reset. Whatever the last session left in the pipe is
  // then drained, because a stale response would be read as the answer to the
  // first command.
  if (!_transport.write(ackFrame(), kCommandTimeout))
    return false;
  std::string discarded;
  while (_transport.read(discarded, std::chrono::milliseconds(10))) {
  }

  std::string out;
  if (!sendCommand(kCmdSetCommandType, std::string(1, '\x01'), out))
    return false;
  if (!sendCommand(kCmdGetFirmwareVersion, {}, out))
    return false;
  return switchRf(false);
}

std::string PhPort100Chipset::firmwareVersion() {
  std::string out;
  if (!sendCommand(kCmdGetFirmwareVersion, {}, out) || out.size() < 2)
    return {};
  // The chip reports the version as packed BCD-looking hex: 0x01 0x11 is
  // v1.11, not v1.17. Printing it in decimal is wrong in a way that looks
  // plausible, which is the worst kind.
  char text[16];
  std::snprintf(text, sizeof(text), "%x.%02x",
                static_cast<unsigned char>(out[1]),
                static_cast<unsigned char>(out[0]));
  return text;
}

bool PhPort100Chipset::switchRf(bool on) {
  std::string out;
  return sendCommand(kCmdSwitchRf, std::string(1, on ? '\x01' : '\x00'), out) &&
         !out.empty() && out[0] == '\x00';
}

bool PhPort100Chipset::setRf(const std::string &bitrate) {
  // (send protocol, send bitrate, receive protocol, receive bitrate).
  static const std::map<std::string, std::string> kSettings = {
      {"212F", std::string("\x01\x01\x0F\x01", 4)},
      {"424F", std::string("\x01\x02\x0F\x02", 4)},
      {"106A", std::string("\x02\x03\x0F\x03", 4)},
      {"106B", std::string("\x03\x07\x0F\x07", 4)},
  };
  const auto setting = kSettings.find(bitrate);
  if (setting == kSettings.end())
    return false;
  std::string out;
  return sendCommand(kCmdInSetRf, setting->second, out) && !out.empty() &&
         out[0] == '\x00';
}

bool PhPort100Chipset::setProtocol(const std::string &keyValuePairs) {
  if (keyValuePairs.empty())
    return true;
  std::string out;
  return sendCommand(kCmdInSetProtocol, keyValuePairs, out) && !out.empty() &&
         out[0] == '\x00';
}

bool PhPort100Chipset::setProtocolDefaults() {
  static const std::string kDefaults(
      "\x00\x18\x01\x01\x02\x01\x03\x00\x04\x00\x05\x00\x06\x00\x07\x08"
      "\x08\x00\x09\x00\x0A\x00\x0B\x00\x0C\x00\x0E\x04\x0F\x00\x10\x00"
      "\x11\x00\x12\x00\x13\x06",
      38);
  return setProtocol(kDefaults);
}

bool PhPort100Chipset::communicate(const std::string &data,
                                   std::chrono::milliseconds timeout,
                                   std::string &out) {
  // The chip counts in units of 100 microseconds.
  long ticks = timeout.count() > 0 ? (timeout.count() + 1) * 10 : 0;
  if (ticks > 0xFFFF)
    ticks = 0xFFFF;
  std::string payload;
  payload += static_cast<char>(ticks & 0xFF);
  payload += static_cast<char>((ticks >> 8) & 0xFF);
  payload += data;

  std::string response;
  if (!sendCommand(kCmdInCommRf, payload, response))
    return false;
  // Four status bytes; all zero means the exchange happened. A timeout here is
  // the ordinary answer to "is there a card", not an error.
  if (response.size() < 5)
    return false;
  for (int i = 0; i < 4; ++i)
    if (response[i] != '\x00')
      return false;
  out = response.substr(5);
  return true;
}
