#pragma once

#include "core/PhDiagnostic.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <cstdint>
#include <memory>
#include <string>

class PhVideoReading;
enum class PhVideoLevels : uint8_t;

// A device that sends video as another machine made it: a capture card, a
// stream, a webcam. What its signal says of its colours is often wrong or
// missing -- nothing on an SDI cable says that a camera is sending its log --
// so a person can say it here, as on a movie.
//
// It is for the picture as it is shown (PhMediaPlayback: a Media Player, a
// Media Texture, the Video Frame node, matting). A sensor of the device gives
// the picture as it came.
class PH_API PhVideoInputResource : public PhDeviceResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhVideoInputResource();
  ~PhVideoInputResource() override;

  // What the numbers in the pictures are in, whatever the signal says: a
  // camera's log, by a name the colour configuration knows. Empty, as the
  // signal says. Followed from the next edited() on.
  void setColorSpace(const std::string &name);
  std::string colorSpace() const;
  bool hasColorSpace() const;
  std::string colorSpaceOptions() const;
  // Which codes the pictures use. Followed at once.
  void setLevels(PhVideoLevels to);
  PhVideoLevels levels() const;
  // What came of the colour space; status() is the device's.
  PhDiagnostic colorStatus() const;
  bool usesColorManagement() const override { return hasColorSpace(); }

  // What those two come to, for whoever shows the pictures.
  const PhVideoReading &reading() const;
  // Whether a picture this hands over as RGB was made on the way by taking the
  // signal's codes for video range, which Full then undoes. False for one that
  // keeps the codes as they are.
  virtual bool expandsVideoRange() const { return true; }

protected:
  void onLoad() override;
  void onEdited() override;

private:
  void readColorSpace();
};
