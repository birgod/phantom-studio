#pragma once

#include "device/PhDeviceService.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhImage;

// A DSLR or mirrorless camera, the part every SDK does differently. A plugin
// implements this and derives a PhStillCameraResource; the thread,
// reconnecting, decoding and saving are written once there.

// The controls a scene can set by name, whatever SDK drives the camera. A
// driver answers to these names and speaks these values, so one asset means the
// same on every platform: "1/125", "5.6", "400", "+1/3", "Daylight". Everything
// else the camera has it lists under the SDK's own names.
namespace PhStillControl {
inline constexpr const char *kIso = "iso";
inline constexpr const char *kAperture = "aperture";
inline constexpr const char *kShutterSpeed = "shutterSpeed";
inline constexpr const char *kExposureCompensation = "exposureCompensation";
inline constexpr const char *kWhiteBalance = "whiteBalance";
} // namespace PhStillControl

// Exposure compensation as both SDKs are made to say it: "0", "+1/3", "-1 2/3".
// Bodies count in thirds or halves, and spell them as they like (-4.6, 0.33).
PH_API std::string phStillStopsText(double stops);

// One camera that can be opened. `id` is what an asset stores, so it has to
// survive replugging as far as the camera lets it. It starts with `name`, the
// model, which PhStillCameraResource also matches on when the id is not found
// (the same camera on another USB port).
struct PhStillCameraInfo {
  std::string id;
  std::string name;
};

struct PhStillCameraControl {
  std::string name;
  std::string label;
  std::string value;
  // What it can be set to now. Empty for a value that is typed, not chosen.
  // Often depends on the mode dial: in P, aperture and shutter speed have none.
  std::vector<std::string> choices;
  bool readOnly = false;
};

// A file as the camera wrote it.
struct PhStillPhoto {
  std::string fileName;
  std::vector<uint8_t> data;
};

enum class PhStillGrab : uint8_t {
  Frame,    // a picture was written
  NotReady, // none yet (the camera is still raising the mirror); ask again
  Failed,   // it will not come without something changing
};

// An open camera. Every call comes from the resource's camera thread, one at a
// time, so an implementation needs no locks of its own for that.
class PhStillCamera {
public:
  virtual ~PhStillCamera() = default;

  // Handle what the camera has queued, without waiting. An SDK's event queue
  // grows if nobody reads it. False when the camera is gone, which closes it;
  // `controlsChanged` says the list controls() answers has moved (the mode dial
  // was turned).
  virtual bool poll(bool &controlsChanged, std::string &error) = 0;

  // Live view, as JPEG. Off by default on every body, and a body without it
  // answers false.
  virtual bool setLiveView(bool on, std::string &error) {
    (void)on;
    error = "This camera has no live view";
    return false;
  }
  virtual PhStillGrab grabLiveView(std::vector<uint8_t> &jpeg,
                                   std::string &error) {
    (void)jpeg;
    error = "This camera has no live view";
    return PhStillGrab::Failed;
  }

  // Take a picture and bring back what it produced, all of it (RAW + JPEG is
  // two files), blocking until it is here. Live view is left as it was found.
  // `keepOnCamera` also writes it to the card; otherwise the card is not
  // touched when the body allows that.
  virtual bool capture(bool keepOnCamera, std::vector<PhStillPhoto> &photos,
                       std::string &error) = 0;

  virtual bool autofocus(std::string &error) {
    error = "This camera cannot be asked to focus";
    return false;
  }

  virtual std::vector<PhStillCameraControl> controls() = 0;
  virtual bool setControl(const std::string &name, const std::string &value,
                          std::string &error) = 0;
};

struct PhStillCaptureResult {
  bool ok = false;
  std::string error;
  // Where each file went, in the order the camera gave them. Empty when the
  // asset saves nothing.
  std::vector<std::string> paths;
  // The picture, when one of the files could be decoded (a RAW alone cannot).
  std::shared_ptr<const PhImage> image;
};

// What a still camera does when asked, next to its Live View and Photo sensors.
// Found on a device with findService<PhStillCameraAccess>().
//
// Runs on the camera's thread and waits for it, for seconds on a long exposure,
// so these are for a worker (an async graph node's job), not the graph thread.
class PH_API PhStillCameraAccess : public PhDeviceService {
public:
  static constexpr const char *kKind = "stillCamera";

  explicit PhStillCameraAccess(std::string name)
      : PhDeviceService(kKind, std::move(name)) {}

  virtual PhStillCaptureResult capture() = 0;
  virtual bool autofocus(std::string &error) = 0;
};
