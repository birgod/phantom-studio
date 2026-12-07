#pragma once

#include <string>

class PhAxisClient;

// A camera's lens as VAPIX's Optics Control (axis-cgi/opticscontrol.cgi)
// has it: a fixed camera with a motorised zoom and focus -- a P1475-LE, not a
// PTZ dome, whose lens is ptz.cgi's.
struct PhAxisOptics {
  // What the lens can do (getCapabilities).
  bool zoom = false;
  bool focus = false;
  float maxMagnification = 1.0f;
  // Where it is (getOptics): the magnification, 1 to maxMagnification, and
  // the focus, 0 to 1, as the camera counts them.
  float magnification = 1.0f;
  float focusPosition = 0.0f;
  bool zoomMoving = false;
  bool focusMoving = false;
};

// The requests, each answered or not; `error` says why not (the camera's own
// message, or that it was not reached). The first optics only: a camera with
// several (a multisensor) is not a lens of this kind.
namespace PhAxisOpticsControl {
bool readCapabilities(PhAxisClient &client, PhAxisOptics &optics,
                      std::string &error);
bool read(PhAxisClient &client, PhAxisOptics &optics, std::string &error);
bool setMagnification(PhAxisClient &client, float magnification,
                      std::string &error);
bool setFocus(PhAxisClient &client, float position, std::string &error);
// Searches for the focus; the camera fails it if another lens request comes
// before it is done, so wait for focusMoving to clear (read) after.
bool autofocus(PhAxisClient &client, std::string &error);
} // namespace PhAxisOpticsControl
