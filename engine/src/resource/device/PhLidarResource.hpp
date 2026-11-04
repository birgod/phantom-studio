#pragma once

#include "PhApi.hpp"
#include "PhDeviceResource.hpp"
#include "PhRange.hpp"
#include <chrono>
#include <functional>
#include <memory>
#include <string>

// A LiDAR as a device asset. Everything every scanner needs is here, written
// once; a plugin derives a type per SDK with that SDK's own settings as
// properties and implements only openLidar().
//
// Sensors:
//   "Points"  the returns of one revolution (or one MEMS frame), in the
//   scanner's
//             frame -- x forward, y left, z up
//   "IMU"     acceleration and angular velocity, when the plugin declares one
//
// A scanner streams over UDP to whatever it was set to, so there is nothing to
// enumerate: while anything uses the asset the driver listens, and being silent
// is not a failure. Nothing is restarted; the sockets stay open, isStreaming
// goes false, and it streams again as soon as it is back. A capture is replayed
// at its recorded pace, again from the start when it ends.
class PH_API PhLidarResource : public PhDeviceResource {
public:
  // The driver thread and its state. Public so the registry stopAll() walks can
  // hold it; opaque (defined in the .cpp).
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhLidarResource();
  ~PhLidarResource() override;

  PhLidarInput getInput() const;
  void setInput(PhLidarInput input);

  // Capture. The file, whether it plays again from the start when it ends, and
  // how fast (1 is as recorded).
  std::string getCapturePath() const;
  void setCapturePath(const std::string &path);
  bool getCaptureRepeat() const;
  void setCaptureRepeat(bool repeat);
  float getCaptureRate() const;
  void setCaptureRate(float rate);

  // Returns closer or further than these are dropped, in metres. 0: no bound of
  // ours, which leaves the scanner's own. Safe from any thread, so a driver can
  // read them for every revolution.
  float getMinDistance() const;
  void setMinDistance(float metres);
  float getMaxDistance() const;
  void setMaxDistance(float metres);

  // What the scanner says it is, once it has been heard from. Empty until then.
  std::string getSerialNumber() const;
  // What the driver is doing, or why it cannot.
  std::string getStatus() const;

  // Stop the driver threads of every live resource `which` picks. A plugin
  // calls this from finalize() for its own types: the code their threads run is
  // the plugin's, and it is unmapped right after.
  static void stopAll(const std::function<bool(PhLidarResource &)> &which);

protected:
  // Start listening, publishing into `sensors`. On the driver thread. Null with
  // the reason in `why` when it cannot start now; it is asked again after
  // retryInterval(), and the reason is logged once. May throw.
  virtual std::unique_ptr<PhLidar> openLidar(const PhLidarConfig &config,
                                             const PhLidarSensors &sensors,
                                             std::string &why) = 0;

  // How long a driver that would not start waits. A scanner with a web API
  // asked on every attempt is asked less often.
  virtual std::chrono::seconds
  retryInterval(const PhLidarConfig &config) const {
    (void)config;
    return std::chrono::seconds(1);
  }

  // Whether the SDK takes the distances when it starts rather than a driver
  // reading them as it goes: changing one then restarts.
  virtual bool distanceRestarts() const { return false; }

  // How fast a capture may play: the SDK's own bound.
  virtual float maxCaptureRate() const { return 100.0f; }

  // Whether there is an "IMU" sensor. A change restarts.
  void declareImu(bool enabled);
  // A setting of the derived type that changes what is listened to: start
  // again.
  void restartLidar();

  // Stop the thread now. A derived type's destructor calls this first, since
  // the thread calls openLidar() -- code that is gone once the derived part is.
  void stopLidar();

  void onEnable() override;
  void onDisable() override;
};
