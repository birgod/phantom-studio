#pragma once

#include "device/screen/PhScreenCapture.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

// Linux: a capture as the desktop's portal grants it
// (org.freedesktop.portal.ScreenCast), over a connection of its own to the
// session's bus. The system ends the capture when that connection goes.
class PhScreenPortal final : public PhScreenGrant {
public:
  static std::shared_ptr<PhScreenPortal>
  ask(const PhScreenCapture::Request &request,
      const std::function<bool()> &waiting, std::string &why);
  ~PhScreenPortal() override;

  std::string token() const override;
  // What to connect to: a node of PipeWire, on a connection of its own, which
  // is the caller's to close. -1 with the reason in `why`.
  uint32_t node() const;
  int openRemote(std::string &why);
  // Takes the bus's messages; true once the desktop has ended the capture.
  bool isClosed();

  PhScreenPortal(const PhScreenPortal &) = delete;
  PhScreenPortal &operator=(const PhScreenPortal &) = delete;

private:
  struct Impl;
  explicit PhScreenPortal(std::unique_ptr<Impl> impl);
  std::unique_ptr<Impl> _impl;
};
