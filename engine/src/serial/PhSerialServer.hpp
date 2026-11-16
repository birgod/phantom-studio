#pragma once

#include "core/PhSubsystem.hpp"
#include "reflection/PhApi.hpp"
#include "serial/PhSerial.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>
#include <vector>

// Engine subsystem for serial (UART/COM) devices. A serial device is exclusive:
// only one handle may open it. This owns one PhSerialPort per device path, runs
// a background reader thread per open port, and fans incoming bytes out to
// every subscriber, so multiple scenes/graphs can share the same physical
// device.
//
// The first subscriber's config opens the port; later subscribers with a
// conflicting config are rejected (subscribe returns 0). Callbacks run on the
// reader thread and must be short.
class PH_API PhSerialServer : public PhSubsystem {
public:
  using DataCallback = std::function<void(const std::string &chunk)>;
  using Subscription = uint64_t;

  PhSerialServer();
  ~PhSerialServer() override;

  bool initialize() override;
  void finalize() override;

  // Available device paths (best-effort snapshot; for editor dropdowns).
  static std::vector<std::string> listPorts();

  // Returns 0 on open failure or config conflict with an already-open port.
  Subscription subscribe(const std::string &path, const PhSerialConfig &config,
                         DataCallback callback);
  void unsubscribe(Subscription subscription);

  // Write to a currently-open port. Returns false if the port is not open.
  bool send(const std::string &path, const std::string &data);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
