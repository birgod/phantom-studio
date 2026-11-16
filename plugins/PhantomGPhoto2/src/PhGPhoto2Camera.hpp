#pragma once

#include <device/stillcamera/PhStillCamera.hpp>

#include <map>
#include <memory>
#include <string>

struct _Camera;
struct _CameraWidget;
struct _GPContext;

// What libgphoto2 calls a setting, and the name and value everything above it
// uses. A body's own spelling goes through `phGPhoto2ValueIn`, and the camera
// remembers it to send back. Exposed for the tests.
//
// Name: the PhStillControl name a widget answers to, or empty for one that has
// none and is listed under its own name.
std::string phGPhoto2ControlName(const std::string &widget);
std::string phGPhoto2ValueIn(const std::string &control,
                             const std::string &raw);

class PhGPhoto2Camera : public PhStillCamera {
public:
  // Null with the reason when it will not open. `port` is libgphoto2's.
  static std::unique_ptr<PhGPhoto2Camera>
  open(const std::string &model, const std::string &port, std::string &error);
  ~PhGPhoto2Camera() override;

  bool poll(bool &controlsChanged, std::string &error) override;
  bool setLiveView(bool on, std::string &error) override;
  PhStillGrab grabLiveView(std::vector<uint8_t> &jpeg,
                           std::string &error) override;
  bool capture(bool keepOnCamera, std::vector<PhStillPhoto> &photos,
               std::string &error) override;
  bool autofocus(std::string &error) override;
  std::vector<PhStillCameraControl> controls() override;
  bool setControl(const std::string &name, const std::string &value,
                  std::string &error) override;

private:
  PhGPhoto2Camera() = default;

  // The reason libgphoto2 gave, for the error it returned: the context's
  // message says more than the code does when there is one.
  std::string reason(int code);
  bool setWidget(const std::string &widget, const std::string &value,
                 std::string &error);
  bool download(const char *folder, const char *file, bool keepOnCamera,
                std::vector<PhStillPhoto> &photos, std::string &error);
  bool setCaptureTarget(bool keepOnCamera, std::string &error);
  void collect(_CameraWidget *widget,
               std::vector<PhStillCameraControl> &controls);

  _Camera *_camera = nullptr;
  _GPContext *_context = nullptr;
  std::string _lastMessage;
  bool _canPreview = false;
  bool _liveView = false;
  int _keptOnCamera = -1; // the capture target last set; -1 not yet

  // Control name -> what libgphoto2 calls the widget, and for each value we
  // show, the body's own spelling.
  std::map<std::string, std::string> _widgets;
  std::map<std::string, std::map<std::string, std::string>> _raw;
};
