#include "PhFtdiIo.hpp"

#include <core/PhLog.hpp>

#include <algorithm>
#include <chrono>
#include <thread>

#include <ftdi.h>
#include <libusb.h>

namespace {

ftdi_interface toFtdiInterface(int channel) {
  switch (channel) {
  case 1:
    return INTERFACE_B;
  case 2:
    return INTERFACE_C;
  case 3:
    return INTERFACE_D;
  default:
    break;
  }
  return INTERFACE_A;
}

unsigned char toBitmodeValue(PhFtdiBitMode mode) {
  switch (mode) {
  case PhFtdiBitMode::Bitbang:
    return BITMODE_BITBANG;
  case PhFtdiBitMode::Mpsse:
    return BITMODE_MPSSE;
  case PhFtdiBitMode::Reset:
    break;
  }
  return BITMODE_RESET;
}

class LibFtdiIo : public PhFtdiIo {
public:
  explicit LibFtdiIo(ftdi_context *context) : _context(context) {}

  ~LibFtdiIo() override {
    if (!_context)
      return;
    // Leave the pins as the chip powers up rather than holding whatever the
    // last scene drove; a latched output on a shared bus outlives the scene
    // that set it.
    ftdi_set_bitmode(_context, 0, BITMODE_RESET);
    ftdi_usb_close(_context);
    // ⚠️ ftdi_free() takes libusb down with it when libftdi created the
    // context, which is what joins libusb's udev hotplug thread. Skipping it
    // leaves that thread running in a library the loader is about to unmap.
    ftdi_free(_context);
  }

  bool setBitMode(unsigned char directions, PhFtdiBitMode mode) override {
    return ftdi_set_bitmode(_context, directions, toBitmodeValue(mode)) == 0;
  }

  bool write(const std::string &bytes) override {
    if (bytes.empty())
      return true;
    const int written = ftdi_write_data(
        _context, reinterpret_cast<const unsigned char *>(bytes.data()),
        static_cast<int>(bytes.size()));
    return written == static_cast<int>(bytes.size());
  }

  bool read(std::string &into, size_t length) override {
    if (length == 0)
      return true;
    // The chip answers when its latency timer expires, so a short read is the
    // normal case and not an error. Give up only when nothing has arrived for
    // long enough that the command clearly went unanswered.
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::milliseconds(500);
    std::string buffer(length, '\0');
    size_t have = 0;
    while (have < length) {
      const int got = ftdi_read_data(
          _context, reinterpret_cast<unsigned char *>(buffer.data() + have),
          static_cast<int>(length - have));
      if (got < 0)
        return false;
      if (got == 0) {
        if (std::chrono::steady_clock::now() >= deadline)
          return false;
        std::this_thread::sleep_for(std::chrono::microseconds(200));
        continue;
      }
      have += static_cast<size_t>(got);
    }
    into.append(buffer);
    return true;
  }

  bool readPins(unsigned char &pins) override {
    return ftdi_read_pins(_context, &pins) == 0;
  }

  bool flush() override { return ftdi_tcioflush(_context) == 0; }

  std::string lastError() const override {
    const char *message = ftdi_get_error_string(_context);
    return message ? message : "";
  }

private:
  ftdi_context *_context = nullptr;
};

} // namespace

std::unique_ptr<PhFtdiIo> phFtdiOpenIo(const PhFtdiDeviceInfo &device,
                                       int channel) {
  ftdi_context *context = ftdi_new();
  if (!context) {
    PH_LOG_ERROR("ftdi: out of memory opening {}", device.id());
    return nullptr;
  }
  // The channel has to be chosen before the device is opened: it selects which
  // USB interface is claimed.
  if (ftdi_set_interface(context, toFtdiInterface(channel)) != 0) {
    PH_LOG_WARN("ftdi: {} has no channel {}", device.id(), channel);
    ftdi_free(context);
    return nullptr;
  }
  if (ftdi_usb_open_bus_addr(context, device.busNumber, device.address) != 0) {
    PH_LOG_WARN("ftdi: cannot open {} channel {}: {}", device.id(), channel,
                ftdi_get_error_string(context));
    ftdi_free(context);
    return nullptr;
  }

  // 1 ms: the MPSSE answers only when the latency timer expires, so the default
  // 16 ms would put that on every register read.
  ftdi_set_latency_timer(context, 1);
  ftdi_tcioflush(context);
  return std::make_unique<LibFtdiIo>(context);
}

std::vector<PhFtdiDeviceInfo>
phFtdiEnumerate(const std::vector<std::string> &extraIds) {
  std::vector<PhFtdiDeviceInfo> found;

  // A context of its own: ftdi_usb_get_strings() opens and closes the device it
  // is asked about, so sharing one with a channel a scene is driving would shut
  // that channel down mid-frame.
  ftdi_context *context = ftdi_new();
  if (!context)
    return found;

  // (0, 0) is libftdi's "the ids FTDI ships with". Anything re-branded has to
  // be named, which is what extraIds carries.
  std::vector<std::pair<int, int>> queries{{0, 0}};
  for (const std::string &text : extraIds) {
    int vendorId = 0;
    int productId = 0;
    if (phFtdiParseUsbId(text, vendorId, productId))
      queries.emplace_back(vendorId, productId);
    else
      PH_LOG_WARN("ftdi: '{}' is not a usb id (expected \"0403:6014\")", text);
  }

  for (const auto &[vendorId, productId] : queries) {
    ftdi_device_list *list = nullptr;
    const int count = ftdi_usb_find_all(context, &list, vendorId, productId);
    if (count < 0) {
      PH_LOG_WARN("ftdi: cannot enumerate: {}", ftdi_get_error_string(context));
      continue;
    }
    for (ftdi_device_list *entry = list; entry; entry = entry->next) {
      libusb_device_descriptor descriptor{};
      if (libusb_get_device_descriptor(entry->dev, &descriptor) != 0)
        continue;

      PhFtdiDeviceInfo device;
      device.vendorId = descriptor.idVendor;
      device.productId = descriptor.idProduct;
      device.busNumber = libusb_get_bus_number(entry->dev);
      device.address = libusb_get_device_address(entry->dev);
      device.chip = phFtdiChipFor(descriptor.idProduct, descriptor.bcdDevice);

      char manufacturer[128] = {};
      char description[128] = {};
      char serial[128] = {};
      if (ftdi_usb_get_strings(
              context, entry->dev, manufacturer, sizeof(manufacturer),
              description, sizeof(description), serial, sizeof(serial)) == 0) {
        device.description = description;
        device.serial = serial;
      } else {
        // ⚠️ libftdi closes the handle it opened on every path but one, and a
        // handle left on the context is reused for the next device in the loop
        // -- which would give that device this one's strings. Closing here
        // makes the loop's invariant true whatever happened.
        ftdi_usb_close(context);
      }

      // The same device answers every query it matches; the standard scan and a
      // named id overlap whenever someone names an id FTDI also ships.
      const bool seen =
          std::any_of(found.begin(), found.end(), [&](const auto &other) {
            return other.busNumber == device.busNumber &&
                   other.address == device.address;
          });
      if (!seen)
        found.push_back(device);
    }
    ftdi_list_free(&list);
  }

  ftdi_free(context);
  return found;
}
