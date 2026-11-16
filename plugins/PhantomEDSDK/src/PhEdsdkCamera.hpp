#pragma once

#include <device/stillcamera/PhStillCamera.hpp>

#include <atomic>
#include <condition_variable>
#include <map>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

struct __EdsObject;

// A session with one EOS body. The SDK is only ever touched on PhEdsdkHost's
// thread; this runs on the resource's thread and hands everything across, so a
// long exposure here does not hold up another camera.
class PhEdsdkCamera : public PhStillCamera {
public:
  // What is connected. "<model>@<port name>" is the id: the SDK gives a port,
  // and a body's serial number only inside a session.
  static std::vector<PhStillCameraInfo> list();
  static std::unique_ptr<PhEdsdkCamera> open(const std::string &id,
                                             std::string &error);
  ~PhEdsdkCamera() override;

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
  PhEdsdkCamera() = default;
  struct Events; // the SDK's callbacks

  bool noteGone(uint32_t error);
  void download(__EdsObject *item);

  __EdsObject *_camera = nullptr;
  bool _liveView = false;

  std::atomic<bool> _lost{false};
  std::atomic<bool> _controlsChanged{false};
  std::string _lostReason;

  // Only on the SDK's thread: control name -> shown value -> the body's code.
  std::map<std::string, std::map<std::string, uint32_t>> _codes;

  // One shot in flight. The SDK's thread fills it; the camera thread waits on
  // it.
  std::mutex _shotMutex;
  std::condition_variable _shotDone;
  std::vector<PhStillPhoto> _shotPhotos;
  std::string _shotError;
};
