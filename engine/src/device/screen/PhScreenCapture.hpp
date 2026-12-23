#pragma once

#include "device/screen/PhScreenPicture.hpp"
#include "reflection/PhApi.hpp"

#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <string>

class PhImage;

// What someone let be captured: a screen, or a window. The system asks them and
// hands this over; it lasts until the last holder lets go of it.
class PH_API PhScreenGrant {
public:
  virtual ~PhScreenGrant();
  // Asks for the same again without asking them, once: whoever keeps it keeps
  // the new one it is answered with. Empty when the system gives none.
  virtual std::string token() const = 0;
};

// Takes pictures of what is on a screen or in a window. Used from one thread at
// a time.
//
// Linux    asks through the desktop's portal (xdg-desktop-portal) and gets the
//          pictures over PipeWire, under Wayland and X11 alike.
// Windows  asks with the picker of Windows.Graphics.Capture. What was chosen is
//          found again by its name, which needs nobody's leave there.
// macOS    asks with ScreenCaptureKit's picker. Finding it again takes the
//          Screen Recording permission; without that nothing is remembered.
class PH_API PhScreenCapture {
public:
  virtual ~PhScreenCapture();

  struct Request {
    bool cursor = true;
    std::string token; // of an earlier grant; empty asks what to capture
  };
  // Asks the system, and waits: for as long as the person takes, or until
  // `waiting` says no. Null when it came to nothing, with the reason in `why`,
  // or with none when they chose nothing or `waiting` ended it.
  // ⚠️ With a token the system may still ask, when it will not have that one.
  static std::shared_ptr<PhScreenGrant>
  ask(const Request &request, const std::function<bool()> &waiting,
      std::string &why);

  // A picture, and when it was taken on the capturing system's clock (0 when
  // it does not say). Called from within pump().
  using PictureListener =
      std::function<void(std::shared_ptr<const PhImage>, int64_t deviceTimeNs)>;
  // ⚠️ On Linux the pointer is as it was asked for.
  static std::unique_ptr<PhScreenCapture>
  open(std::shared_ptr<PhScreenGrant> grant, bool cursor,
       PictureListener listener, std::string &why);

  // Takes what has come, waiting for up to `budget` for it. A screen on which
  // nothing moves sends none.
  enum class State {
    Running,
    Ended, // the window was closed, or the person ended it
    Failed // error() says why; the same grant may do again
  };
  virtual State pump(std::chrono::milliseconds budget) = 0;
  virtual std::string error() const = 0;

  // The last picture is given out again when the crop is another.
  virtual void setCrop(const PhScreenCrop &crop) = 0;
  // At most so many pictures a second; 0 is as many as come. The last of
  // several always gets there, late rather than never.
  virtual void setMaxRate(double perSecond) = 0;
  // Whether a picture came, and how large what is captured is.
  virtual int width() const = 0;
  virtual int height() const = 0;
};
