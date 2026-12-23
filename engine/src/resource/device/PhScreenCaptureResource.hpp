#pragma once

#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <memory>
#include <string>

// A screen or a window of this machine as a device asset: another program's
// picture, live.
//
// What it offers:
//   "Color"  camera sensor (PhCameraSensor): RGBA8, one whenever something
//            moved there. No lens (its intrinsics are not valid).
//
// What is captured is the person's to choose, in the system's own window
// (choose()). The machine remembers it, where the system lets it: the asset
// has a name for the choice (`choice`), and what the system gave for it is a
// secret of this machine (PhCredentialSettings), so a project opened on another
// one is asked anew there. It is never asked by itself.
class PH_API PhScreenCaptureResource : public PhDeviceResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhScreenCaptureResource();
  ~PhScreenCaptureResource() override;

  // Opens the system's window to choose in; what is captured now goes on until
  // something else was chosen.
  void choose();
  bool isChoosing() const;
  // Captures nothing, and forgets what was chosen.
  void forget();

  // What this machine remembers the choice under. Made by choose().
  std::string choice() const;
  void setChoice(const std::string &choice);

  bool showsCursor() const;
  void setShowsCursor(bool shows);
  // Pictures a second at most; 0 is as many as the screen has.
  float maxRate() const;
  void setMaxRate(float perSecond);

  // What is left out at each edge, in pixels.
  int cropLeft() const;
  void setCropLeft(int pixels);
  int cropTop() const;
  void setCropTop(int pixels);
  int cropRight() const;
  void setCropRight(int pixels);
  int cropBottom() const;
  void setCropBottom(int pixels);

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
  void applyLiveSettings(Driver &driver) override;
  void onEnable() override;
  void onDisable() override;
};
