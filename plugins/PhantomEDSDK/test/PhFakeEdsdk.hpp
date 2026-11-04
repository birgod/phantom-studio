#pragma once

#include <cstdint>
#include <functional>
#include <map>
#include <string>
#include <vector>

// A fake of Canon's C API, with the real headers, standing where libEDSDK
// would. What it can check is the procedure -- which thread, in which order,
// what is released, what the body would refuse -- and not that a real body
// behaves so. Its rules are the ones the SDK's manual and its samples give.
namespace PhFakeEdsdk {

struct Body {
  std::string description = "Canon EOS 100D";
  std::string port = "\\\\?\\usb#vid_04a9&pid_3270#1";
};

struct State {
  // The world.
  std::vector<Body> bodies{Body{}};
  std::map<uint32_t, uint32_t> properties;
  std::map<uint32_t, std::vector<int32_t>> offered;
  std::string productName = "Canon EOS Kiss X7";
  std::string lensName = "EF-S18-55mm";
  std::vector<uint8_t> liveFrame{0xff, 0xd8, 0x01, 0xff, 0xd9};
  std::vector<uint8_t> file{0xff, 0xd8, 0x02, 0x03, 0xff, 0xd9};

  // What is about to go wrong.
  int notReadyFrames = 0;
  int busyAnswers = 0;
  uint32_t shutterError = 0;
  uint32_t captureErrorEvent = 0;
  bool startRefused = false;
  bool silentShot = false; // the picture never comes

  // What it saw.
  int wrongThreadCalls = 0;
  int sdkStarts = 0;
  int sdkTerminates = 0;
  int sessionsOpened = 0;
  int sessionsClosed = 0;
  int shutterPresses = 0;
  int shutterReleases = 0;
  int focusStarts = 0;
  int focusStops = 0;
  int extended = 0;
  int downloadsCompleted = 0;
  bool shutterHeld = false;
  bool capacitySet = false;
  bool handlersCleared = false;
};

// Everything back to a new world. The SDK must not be running.
void reset();
// Under the fake's lock.
void with(const std::function<void(State &)> &fn);
int liveObjects();

// Queue what a real body does on its own: delivered from EdsGetEvent.
void pushPropertyChanged(uint32_t property);
void pushShutdown();
void pushWillSoonShutDown();

} // namespace PhFakeEdsdk
