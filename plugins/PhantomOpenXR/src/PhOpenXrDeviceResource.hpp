#pragma once

#include <PhDeviceResource.hpp>
#include <memory>
#include <string>

class PhSceneRuntime;

// A VR headset, through whichever OpenXR runtime the machine has, as a device:
//
//   Pose sensors   "Head", "Left Eye", "Right Eye", "Left Hand", "Right Hand",
//                  "Left Aim", "Right Aim". In the scene's axes, from the
//                  tracking origin: a Tracked Pose component on a child of the
//                  rig follows them.
//   "Gamepad"      the controllers as one pad, for the nodes that read one:
//                  sticks, triggers, squeeze as shoulders, A/B/X/Y.
//   "Rumble Left", "Rumble Right"   Level actuators.
//
// The session runs while something uses the device. What it shows is a scene's,
// when an OpenXR View component says so (attachView): the runtime's own clock
// then steps that scene, one step for each frame the headset asks for.
//
// ⚠️ Each picture is handed in with the place it was drawn from, not where the
// head is by then (PhSceneRenderEye::tag): the runtime's compositor moves it
// the rest of the way. Handing in the latest place makes the world swim with
// the head whenever a picture comes late.
class PhOpenXrDeviceResource : public PhDeviceResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhOpenXrDeviceResource();
  ~PhOpenXrDeviceResource() override;

  // The size of the pictures, against what the runtime recommends for its
  // headset. Starts the session over.
  float getRenderScale() const;
  void setRenderScale(float scale);

  std::string getStatus() const;
  std::string getRuntimeName() const;
  // Both eyes' size, as drawn.
  int getEyeWidth() const;
  int getEyeHeight() const;
  // Frames handed in to the runtime with a picture, and without one.
  uint64_t getFramesShown() const;
  uint64_t getFramesBlank() const;
  // Frames the runtime turned away, and controller bindings it would not take.
  uint64_t getFramesRefused() const;
  uint64_t getBindingsRefused() const;

  // Draws this scene for the headset, from the eyes on `anchorNodeId` (its node
  // stands for the tracking origin). One at a time: the last to ask has it.
  void attachView(const std::shared_ptr<PhSceneRuntime> &runtime,
                  const std::string &anchorNodeId, float nearPlane,
                  float farPlane);
  void detachView(const std::string &anchorNodeId);

  // Every session's thread: they run this module's code.
  static void stopAll();

protected:
  void onEnable() override;
  void onDisable() override;
};
