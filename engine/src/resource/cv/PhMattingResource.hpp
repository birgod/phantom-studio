#pragma once

#include "core/PhRef.hpp"
#include "cv/PhMatting.hpp"
#include "reflection/PhApi.hpp"
#include "resource/device/PhProcessorResource.hpp"

#include <memory>
#include <string>

class PhMlSession;
class PhModelResource;

// A picture with the person cut out (PhMatting.hpp), as a device:
// "Cutout" is the picture with the person's alpha (RGBA8, straight), "Matte"
// the alpha alone (R8). A Media Player shows the cutout over whatever is
// beneath its layer; anything that reads a picture reads either.
//
// The picture comes from what a Media Player shows (PhMediaPlayback): a
// device with a picture (a webcam, a still camera's Live View, a depth
// camera's Color), or a media input (a movie -- played looped and silent --, an
// NDI stream, a capture card).
//
// The model is a project asset (.onnx) loaded into a session of this asset's
// own, run on its own thread on the newest frame. Robust Video Matting is the
// one for live video: it remembers the frames before, so the edges hold still.
class PH_API PhMattingResource : public PhProcessorResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhMattingResource();
  ~PhMattingResource() override;

  PhRef<PhResource> getSource() const;
  void setSource(PhRef<PhResource> source);
  // A device's picture sensor; empty, its first.
  std::string getSensor() const;
  void setSensor(const std::string &name);
  bool hasDeviceSource() const;
  std::string sourceChoices() const;
  std::string sensorChoices() const;

  PhRef<PhModelResource> getModel() const;
  void setModel(PhRef<PhModelResource> model);

  int getResolution() const;
  void setResolution(int pixels);
  PhMattingValues getValues() const;
  void setValues(PhMattingValues values);
  float getClipBlack() const;
  void setClipBlack(float value);
  float getClipWhite() const;
  void setClipWhite(float value);
  bool getDecontaminate() const;
  void setDecontaminate(bool on);

  // Frames matted per second.
  float getRate() const;

  // A session of the model's for a matting of the caller's own (the Matting
  // node's). Says why not when there is none.
  static std::unique_ptr<PhMlSession> openSession(const PhModelResource *model,
                                                  std::string &error);

protected:
  void onEnable() override;
  void onDisable() override;
};
