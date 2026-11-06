#pragma once

#include <cstdint>
#include <memory>
#include <string>

struct PhPcapApi;

// The network interfaces, as a property's choices. A property's choices are
// asked for on the scene's thread, again and again, and how long looking takes
// is up to the drivers: so this answers at once from what was last found out,
// and has that looked up again on a thread of its own when it is old.
class PhPcapDeviceList {
public:
  PhPcapDeviceList();
  ~PhPcapDeviceList();

  PhPcapDeviceList(const PhPcapDeviceList &) = delete;
  PhPcapDeviceList &operator=(const PhPcapDeviceList &) = delete;

  // "name\tlabel" per line, nothing chosen first and `current` among them
  // whether or not it is here now.
  std::string choices(const std::string &current) const;
  // Bumped when the choices change, so a panel can be told.
  uint64_t revision() const;
  // Has them looked up now, ready for whoever asks next.
  void refresh() const;

  // Testing: a capturing half other than the real one.
  void setApi(const PhPcapApi *api);

  // Every lookup finishes: the plugin's code is about to go.
  static void stopAll();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
