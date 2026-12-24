#pragma once

#include "reflection/PhApi.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// The HID devices of this computer: what is plugged in, and one of them open
// to be read. Keyboards are not among them, nor is a device that is one
// besides.
namespace PhHidAccess {

struct PH_API Info {
  // What a project keeps: its maker, its product and what it is, the same on
  // every computer; with its serial number where two alike are plugged in.
  // "046d:c62b/0001.0008", "046d:c62b/0001.0008#4711".
  std::string id;
  std::string name; // as it calls itself
  std::string path; // here and now
};
PH_API std::vector<Info> list();
// The one `id` is of, or, where the system tells it apart otherwise, one of
// the same maker and product; null for none.
PH_API const Info *find(std::span<const Info> all, std::string_view id);

// An open one.
class PH_API Link {
public:
  virtual ~Link() = default;
  virtual std::string name() const = 0;
  // Its report descriptor, empty when it tells none.
  virtual std::vector<uint8_t> descriptor() = 0;
  // One report: its bytes, 0 when none came in time, -1 when it is gone.
  virtual int read(std::span<uint8_t> out,
                   std::chrono::milliseconds timeout) = 0;
};
// Null with the reason in `why`.
PH_API std::unique_ptr<Link> open(const std::string &id, std::string &why);

} // namespace PhHidAccess
