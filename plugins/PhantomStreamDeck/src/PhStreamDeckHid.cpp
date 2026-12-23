#include "PhStreamDeckHid.hpp"

#include "PhStreamDeck.hpp"

#include <algorithm>
#include <mutex>

#include <hidapi/hidapi.h>

namespace {

// What a serial number is made of; anything else is left out.
std::string plain(const wchar_t *text) {
  std::string out;
  for (; text && *text; ++text)
    if (*text > L' ' && *text < 0x7F)
      out += static_cast<char>(*text);
  return out;
}

// HIDAPI starts, lists, opens and ends on one thread at a time, also when one
// of these goes as the next one comes. It starts again by itself.
std::mutex &libraryMutex() {
  static std::mutex mutex;
  return mutex;
}

class SystemDeck final : public PhStreamDeckHid::Deck {
public:
  // Keeps the library, which its handle is of.
  SystemDeck(hid_device *device, std::shared_ptr<PhStreamDeckHid> library)
      : _library(std::move(library)), _device(device) {}
  ~SystemDeck() override { hid_close(_device); }

  int read(std::span<uint8_t> out, std::chrono::milliseconds most) override {
    return hid_read_timeout(_device, out.data(), out.size(),
                            static_cast<int>(most.count()));
  }
  bool write(const std::vector<uint8_t> &report) override {
    return hid_write(_device, report.data(), report.size()) >= 0;
  }
  bool sendFeature(const std::vector<uint8_t> &report) override {
    return hid_send_feature_report(_device, report.data(), report.size()) >= 0;
  }

private:
  std::shared_ptr<PhStreamDeckHid> _library;
  hid_device *_device;
};

class SystemHid final : public PhStreamDeckHid,
                        public std::enable_shared_from_this<SystemHid> {
public:
  SystemHid() {
    const std::lock_guard lock(libraryMutex());
    hid_init();
  }
  ~SystemHid() override {
    const std::lock_guard lock(libraryMutex());
    hid_exit();
  }

  std::vector<Info> list() override {
    const std::lock_guard lock(libraryMutex());
    std::vector<Info> found;
    hid_device_info *all = hid_enumerate(kPhStreamDeckVendor, 0);
    for (const hid_device_info *each = all; each; each = each->next) {
      if (!PhStreamDeckModel::of(each->product_id))
        continue;
      Info info{each->product_id, plain(each->serial_number), each->path};
      // Windows lists each of its collections.
      if (info.serial.empty() ||
          std::ranges::none_of(found, [&](const Info &other) {
            return other.product == info.product && other.serial == info.serial;
          }))
        found.push_back(std::move(info));
    }
    hid_free_enumeration(all);
    return found;
  }

  std::unique_ptr<Deck> open(const Info &info, std::string &why) override {
    const std::lock_guard lock(libraryMutex());
    if (hid_device *device = hid_open_path(info.path.c_str()))
      return std::make_unique<SystemDeck>(device, shared_from_this());
    why = "Cannot open " + info.name() + ".";
#if defined(__linux__)
    why += " This user may not use it: see the README of the Stream Deck "
           "plugin for the udev rule.";
#endif
    return nullptr;
  }
};

} // namespace

std::string PhStreamDeckHid::Info::name() const {
  const PhStreamDeckModel *model = PhStreamDeckModel::of(product);
  std::string name = model ? model->name : "Stream Deck";
  if (!serial.empty())
    name += " (" + serial + ")";
  return name;
}

std::shared_ptr<PhStreamDeckHid> PhStreamDeckHid::ofSystem() {
  static std::mutex mutex;
  static std::weak_ptr<SystemHid> current;
  const std::lock_guard lock(mutex);
  auto hid = current.lock();
  if (!hid)
    current = hid = std::make_shared<SystemHid>();
  return hid;
}
