#pragma once

#include <resource/device/PhPtzCameraResource.hpp>

#include <memory>
#include <optional>
#include <string>

// Panasonic's pan-tilt head commands, as its "HD Integrated Camera Interface
// Specifications" give them: http://<camera>/cgi-bin/aw_ptz?cmd=%23<command>
// &res=1, answered "200 OK" with the command echoed in lower case ("#APC" ->
// "aPC...") or an error, ER1 / ER2 / ER3.
//
//   #APC pppp tttt   pan and tilt, 0000h to FFFFh, 8000h the centre. Pan grows
//                    clockwise (to the right), tilt downwards
//   #LPI             zoom, focus and iris, 555h to FFFh each: wide to tele,
//                    near to far, closed to open
//   #PTS pp tt       turn: 50 still, 51-99 right / up faster, 49-01 left / down
//   #AXZ / #AXF / #AXI zzz   zoom / focus / iris to
//   #D1 n            auto focus off (0) or on (1)
//
// ⚠️ The specification wants 130 ms between one command and the next, so a head
// is asked where it points only a few times a second. Tracking that has to keep
// up with a moving camera takes the FreeD the head itself sends (AW-UE150 and
// others).
namespace PhPanasonicPtz {
// The command's path and query.
std::string path(const std::string &command);
// The 4-digit hex of a position, the 3-digit of a ring, the 2-digit speed.
std::string position(int value);
std::string ring(int value);
// The answer's data after its echoed name, or null for an error or a reply to
// something else.
std::optional<std::string> answer(const std::string &body,
                                  const std::string &name);
} // namespace PhPanasonicPtz

// A Panasonic PTZ camera as a device (see PhPtzCameraResource).
class PhPanasonicPtzResource : public PhPtzCameraResource {
public:
  struct Settings;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPanasonicPtzResource();
  ~PhPanasonicPtzResource() override;

  const std::string &getHost() const;
  void setHost(const std::string &host);
  int getPort() const;
  void setPort(int port);
  // Position units in a degree: 65536 / 540 for the AW-HE / UE heads (pan
  // 2D08h to D2F5h is -175 to +175 degrees). Negative turns the other way.
  double getUnitsPerDegree() const;
  void setUnitsPerDegree(double units);
  // The head's fastest turn, degrees a second: what speed 99 means.
  double getFastestPan() const;
  void setFastestPan(double degreesPerSecond);
  double getFastestTilt() const;
  void setFastestTilt(double degreesPerSecond);

  // Testing: the gap the specification wants between commands, milliseconds.
  void setCommandGap(int milliseconds);

protected:
  std::unique_ptr<PhPtzCamera> openCamera(std::string &why) override;
};
