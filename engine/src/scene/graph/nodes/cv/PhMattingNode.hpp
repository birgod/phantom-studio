#pragma once

#include "core/PhRef.hpp"
#include "cv/PhMatting.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhAsyncGraphNode.hpp"

#include <memory>

class PhModelResource;

// A picture with the person cut out (PhMatting.hpp): `image` is the picture
// with the person's alpha (RGBA8, straight), `matte` the alpha alone (R8).
// Pictures one after another (a video's frames) keep a recurrent model's
// memory; a still picture is matted on its own. For a camera, the Matting
// device asset does the same on a thread of its own.
class PH_API PhMattingNode : public PhAsyncGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMattingNode();
  ~PhMattingNode() override;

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

  bool prepareJob() override;
  void runJob() override;
  void publishResult() override;
  void onAsyncReset() override;
};
