#if defined(__APPLE__) && defined(__OBJC__)

// ScreenCaptureKit is spoken in Objective-C: this file is compiled as
// Objective-C++, with reference counting left to the compiler (see the engine's
// CMakeLists).
#include "core/PhImage.hpp"
#include "device/screen/PhScreenCapture.hpp"
#include "device/screen/PhScreenPacing.hpp"
#include "video/PhVideoFramePool.hpp"

#include <algorithm>
#include <chrono>
#include <cmath>
#include <condition_variable>
#include <format>
#include <functional>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#import <ColorSync/ColorSync.h>
#import <CoreGraphics/CoreGraphics.h>
#import <CoreMedia/CoreMedia.h>
#import <CoreVideo/CoreVideo.h>
#import <Foundation/Foundation.h>
#import <ScreenCaptureKit/ScreenCaptureKit.h>

namespace {

std::string said(NSError *error) {
  NSString *text = error.localizedDescription;
  return text.length ? text.UTF8String : "it does not say why";
}
std::string textOf(NSString *text) { return text ? text.UTF8String : ""; }

// What the system answers from a thread of its own, once.
template <typename T> struct Answer {
  std::mutex mutex;
  std::condition_variable came;
  bool done = false;
  T value{};
  std::string why;

  void give(T answer, std::string reason = {}) {
    {
      std::lock_guard lock(mutex);
      if (done)
        return;
      done = true;
      value = std::move(answer);
      why = std::move(reason);
    }
    came.notify_all();
  }
  // Whether it came before `waiting` said no.
  bool wait(const std::function<bool()> &waiting) {
    std::unique_lock lock(mutex);
    while (!done) {
      if (!waiting())
        return false;
      came.wait_for(lock, std::chrono::milliseconds(50));
    }
    return true;
  }
};
using Picked = Answer<SCContentFilter *>;

} // namespace

@interface PhScreenPicking : NSObject <SCContentSharingPickerObserver> {
@public
  std::shared_ptr<Picked> answer;
}
@end

@implementation PhScreenPicking
- (void)contentSharingPicker:(SCContentSharingPicker *)picker
         didUpdateWithFilter:(SCContentFilter *)filter
                   forStream:(SCStream *)stream {
  answer->give(filter);
}
- (void)contentSharingPicker:(SCContentSharingPicker *)picker
          didCancelForStream:(SCStream *)stream {
  answer->give(nil);
}
- (void)contentSharingPickerStartDidFailWithError:(NSError *)error {
  answer->give(nil, std::format("macOS does not let a screen be chosen: {}",
                                said(error)));
}
@end

namespace {

// The picker is there while anyone asks with it or captures what it gave, and
// so is its sign in the menu bar.
class PickerUse {
public:
  PickerUse() { change(1); }
  ~PickerUse() { change(-1); }
  PickerUse(const PickerUse &) = delete;
  PickerUse &operator=(const PickerUse &) = delete;

private:
  static void change(int by) {
    dispatch_async(dispatch_get_main_queue(), ^{
      static int users = 0; // the main thread's
      users += by;
      SCContentSharingPicker.sharedPicker.active = users > 0;
    });
  }
};

class FilterGrant final : public PhScreenGrant {
public:
  FilterGrant(SCContentFilter *filter, std::string token,
              std::shared_ptr<PickerUse> picker)
      : _filter(filter), _token(std::move(token)), _picker(std::move(picker)) {}
  std::string token() const override { return _token; }
  SCContentFilter *filter() const { return _filter; }

private:
  SCContentFilter *_filter;
  std::string _token;
  std::shared_ptr<PickerUse> _picker; // null for one found again
};

// ── What was chosen, by names it has again tomorrow ──────────────────────

std::string nameOf(SCDisplay *display) {
  const CFUUIDRef id = CGDisplayCreateUUIDFromDisplayID(display.displayID);
  if (!id)
    return {};
  NSString *text = CFBridgingRelease(CFUUIDCreateString(nullptr, id));
  CFRelease(id);
  return textOf(text);
}

std::string tokenOf(SCContentFilter *filter) {
  // Without the permission it could not be found again.
  if (!CGPreflightScreenCaptureAccess())
    return {};
  if (filter.style == SCShareableContentStyleWindow) {
    SCWindow *window = filter.includedWindows.firstObject;
    return window
               ? std::format("window\n{}\n{}",
                             textOf(window.owningApplication.bundleIdentifier),
                             textOf(window.title))
               : std::string{};
  }
  SCDisplay *display = filter.includedDisplays.firstObject;
  const std::string name = display ? nameOf(display) : std::string{};
  return name.empty() ? std::string{} : "screen\n" + name;
}

// What a token stands for now. Null with the reason in `why`, or without one
// when `waiting` ended it.
SCContentFilter *filterOf(const std::string &token,
                          const std::function<bool()> &waiting,
                          std::string &why) {
  auto answer = std::make_shared<Answer<SCShareableContent *>>();
  [SCShareableContent
      getShareableContentExcludingDesktopWindows:YES
                             onScreenWindowsOnly:NO
                               completionHandler:^(SCShareableContent *content,
                                                   NSError *error) {
                                 answer->give(content, error ? said(error)
                                                             : std::string{});
                               }];
  if (!answer->wait(waiting))
    return nil;
  if (!answer->value) {
    why = std::format("macOS does not say what there is to capture: {}",
                      answer->why);
    return nil;
  }
  const size_t first = token.find('\n');
  const size_t second =
      first == std::string::npos ? first : token.find('\n', first + 1);
  const auto part = [&](size_t from, size_t to) {
    return from == std::string::npos ? std::string{}
           : to == std::string::npos ? token.substr(from + 1)
                                     : token.substr(from + 1, to - from - 1);
  };
  const std::string name = part(first, second),
                    title = part(second, token.npos);
  if (token.starts_with("screen\n")) {
    for (SCDisplay *display in answer->value.displays)
      if (nameOf(display) == name)
        return [[SCContentFilter alloc] initWithDisplay:display
                                       excludingWindows:@[]];
    why = "The screen that was chosen is not connected.";
    return nil;
  }
  // A title changes with what is open in it; another window of the program is
  // the next best. Of the same title the one on the screen goes first: one that
  // was closed can still be listed, and gives no pictures.
  SCWindow *next = nil, *hidden = nil;
  for (SCWindow *window in answer->value.windows) {
    if (textOf(window.owningApplication.bundleIdentifier) != name)
      continue;
    if (textOf(window.title) == title) {
      if (window.onScreen) {
        next = window;
        hidden = nil;
        break;
      }
      if (!hidden)
        hidden = window;
    }
    if (!next && window.onScreen && window.windowLayer == 0 &&
        window.title.length)
      next = window;
  }
  if (hidden)
    next = hidden;
  if (!next) {
    why = std::format("The window that was chosen is not open: {} ({}).", title,
                      name);
    return nil;
  }
  return [[SCContentFilter alloc] initWithDesktopIndependentWindow:next];
}

// Asks the person. Null when they chose nothing, or `waiting` ended it.
SCContentFilter *pick(const std::function<bool()> &waiting, std::string &why) {
  auto answer = std::make_shared<Picked>();
  PhScreenPicking *picking = [PhScreenPicking new];
  picking->answer = answer;
  dispatch_async(dispatch_get_main_queue(), ^{
    SCContentSharingPicker *picker = SCContentSharingPicker.sharedPicker;
    SCContentSharingPickerConfiguration *configuration =
        [SCContentSharingPickerConfiguration new];
    configuration.allowedPickerModes = SCContentSharingPickerModeSingleWindow |
                                       SCContentSharingPickerModeSingleDisplay;
    configuration.allowsChangingSelectedContent = NO;
    picker.defaultConfiguration = configuration;
    [picker addObserver:picking];
    [picker present];
  });
  const bool came = answer->wait(waiting);
  dispatch_async(dispatch_get_main_queue(), ^{
    [SCContentSharingPicker.sharedPicker removeObserver:picking];
  });
  if (!came)
    return nil;
  why = answer->why;
  return answer->value;
}

// ── Capturing ────────────────────────────────────────────────────────────

// What comes from the system's thread, which may be at it while a capture goes.
struct Arrivals {
  std::mutex mutex;
  std::condition_variable came;
  CMSampleBufferRef newest = nullptr;
  bool ended = false;
  std::string error;

  Arrivals() = default;
  ~Arrivals() {
    if (newest)
      CFRelease(newest);
  }
  Arrivals(const Arrivals &) = delete;
  Arrivals &operator=(const Arrivals &) = delete;

  void put(CMSampleBufferRef sample) {
    CFRetain(sample);
    {
      std::lock_guard lock(mutex);
      std::swap(newest, sample);
    }
    if (sample)
      CFRelease(sample);
    came.notify_all();
  }
  void stop(NSError *error) {
    {
      std::lock_guard lock(mutex);
      // The person ended it, or the window it was of is gone.
      if ([error.domain isEqualToString:SCStreamErrorDomain] &&
          (error.code == SCStreamErrorUserStopped ||
           error.code == SCStreamErrorNoCaptureSource ||
           error.code == SCStreamErrorSystemStoppedStream))
        ended = true;
      else if (this->error.empty())
        this->error = std::format("macOS stopped the capture: {}", said(error));
    }
    came.notify_all();
  }
};

// Whether a window is there, on the screen or not. Yes where the system does
// not say.
bool isOpen(CGWindowID window) {
  NSArray *found = CFBridgingRelease(
      CGWindowListCopyWindowInfo(kCGWindowListOptionIncludingWindow, window));
  return !found || found.count > 0;
}

NSDictionary *aboutFrame(CMSampleBufferRef sample) {
  NSArray *all = (__bridge NSArray *)CMSampleBufferGetSampleAttachmentsArray(
      sample, false);
  return all.firstObject;
}

} // namespace

@interface PhScreenReceiver : NSObject <SCStreamOutput, SCStreamDelegate> {
@public
  std::shared_ptr<Arrivals> arrivals;
}
@end

@implementation PhScreenReceiver
- (void)stream:(SCStream *)stream
    didOutputSampleBuffer:(CMSampleBufferRef)sample
                   ofType:(SCStreamOutputType)type {
  if (type != SCStreamOutputTypeScreen || !CMSampleBufferIsValid(sample))
    return;
  // One that is not complete has no picture: nothing changed.
  NSNumber *status = aboutFrame(sample)[SCStreamFrameInfoStatus];
  if (!status || status.integerValue != SCFrameStatusComplete ||
      !CMSampleBufferGetImageBuffer(sample))
    return;
  arrivals->put(sample);
}
- (void)stream:(SCStream *)stream didStopWithError:(NSError *)error {
  arrivals->stop(error);
}
@end

namespace {

class MacCapture final : public PhScreenCapture {
public:
  MacCapture(std::shared_ptr<FilterGrant> grant, bool cursor,
             PictureListener listener)
      : _grant(std::move(grant)), _cursor(cursor),
        _listener(std::move(listener)) {}
  ~MacCapture() override {
    [_stream stopCaptureWithCompletionHandler:nil];
    if (_held)
      CFRelease(_held);
  }

  bool start(std::string &why) {
    _receiver = [PhScreenReceiver new];
    _receiver->arrivals = _arrivals;
    SCContentFilter *filter = _grant->filter();
    if (filter.style == SCShareableContentStyleWindow)
      _window = filter.includedWindows.firstObject.windowID;
    _pixelsPerPoint = filter.pointPixelScale;
    _wide = std::lround(filter.contentRect.size.width * filter.pointPixelScale);
    _high =
        std::lround(filter.contentRect.size.height * filter.pointPixelScale);
    _stream = [[SCStream alloc] initWithFilter:filter
                                 configuration:configuration()
                                      delegate:_receiver];
    NSError *error = nil;
    if (![_stream addStreamOutput:_receiver
                             type:SCStreamOutputTypeScreen
               sampleHandlerQueue:dispatch_queue_create("Screen Capture",
                                                        DISPATCH_QUEUE_SERIAL)
                            error:&error]) {
      why = std::format("macOS does not capture it: {}", said(error));
      return false;
    }
    // Not `this`: it may be gone by then.
    const std::shared_ptr<Arrivals> arrivals = _arrivals;
    [_stream startCaptureWithCompletionHandler:^(NSError *failed) {
      if (failed)
        arrivals->stop(failed);
    }];
    return true;
  }

  State pump(std::chrono::milliseconds budget) override {
    @autoreleasepool {
      CMSampleBufferRef came = nullptr;
      {
        std::unique_lock lock(_arrivals->mutex);
        _arrivals->came.wait_for(lock, _pacing.wait(budget), [&] {
          return _arrivals->newest || _arrivals->ended ||
                 !_arrivals->error.empty();
        });
        if (_arrivals->ended)
          return State::Ended;
        if (!_arrivals->error.empty()) {
          _error = _arrivals->error;
          return State::Failed;
        }
        std::swap(came, _arrivals->newest);
      }
      if (came) {
        // It stays: a screen where nothing moves sends no more.
        if (_held)
          CFRelease(_held);
        _held = came;
        _pacing.holds();
        follow();
        _lookNext = Clock::now() + kLookEvery;
      } else if (_window && Clock::now() >= _lookNext) {
        // ⚠️ macOS 26 may say nothing of a window that closed, and only send no
        // more of it: as it does of one where nothing moves.
        if (!isOpen(_window))
          return State::Ended;
        _lookNext = Clock::now() + kLookEvery;
      }
      if (_pacing.take())
        give();
    }
    return State::Running;
  }

  std::string error() const override { return _error; }
  int width() const override { return _width; }
  int height() const override { return _height; }
  void setCrop(const PhScreenCrop &crop) override { _pacing.setCrop(crop); }
  void setMaxRate(double perSecond) override { _pacing.setMaxRate(perSecond); }

private:
  using Clock = std::chrono::steady_clock;
  static constexpr std::chrono::milliseconds kLookEvery{500};

  SCStreamConfiguration *configuration() const {
    SCStreamConfiguration *made = [SCStreamConfiguration new];
    made.width = static_cast<size_t>(std::max(_wide, 1L));
    made.height = static_cast<size_t>(std::max(_high, 1L));
    made.pixelFormat = kCVPixelFormatType_32BGRA;
    made.colorSpaceName = kCGColorSpaceSRGB;
    made.captureResolution = SCCaptureResolutionBest;
    made.showsCursor = _cursor;
    made.ignoreShadowsSingleWindow = YES;
    // As they come: the pacing is ours, which keeps the last of several.
    made.minimumFrameInterval = kCMTimeZero;
    // One is held here, one waits, and the rest are on their way.
    made.queueDepth = 5;
    return made;
  }

  // Where in the frame the content is, in pixels, and how large it is on the
  // screen, in points.
  struct Content {
    CGRect part = CGRectNull;
    CGSize points = CGSizeZero;
  };
  static Content contentOf(CMSampleBufferRef sample) {
    NSDictionary *about = aboutFrame(sample);
    Content content;
    NSDictionary *rect = about[SCStreamFrameInfoContentRect];
    NSNumber *pixels = about[SCStreamFrameInfoScaleFactor];
    NSNumber *shrunk = about[SCStreamFrameInfoContentScale];
    CGRect points;
    if (!rect || !CGRectMakeWithDictionaryRepresentation(
                     (__bridge CFDictionaryRef)rect, &points))
      return content;
    const double each = pixels ? pixels.doubleValue : 1.0;
    content.part =
        CGRectMake(points.origin.x * each, points.origin.y * each,
                   points.size.width * each, points.size.height * each);
    const double scale =
        shrunk && shrunk.doubleValue > 0.0 ? shrunk.doubleValue : 1.0;
    content.points =
        CGSizeMake(points.size.width / scale, points.size.height / scale);
    return content;
  }

  // A window that is another size now is asked for at that size. The pixels to
  // a point are the screen's and not the frame's: a window much smaller than
  // the frame is drawn larger in it, by as many whole times as there is room
  // for, and would be asked for like that from then on.
  void follow() {
    const Content content = contentOf(_held);
    if (CGRectIsNull(content.part) || CGRectIsEmpty(content.part))
      return;
    const long wide = std::lround(content.points.width * _pixelsPerPoint);
    const long high = std::lround(content.points.height * _pixelsPerPoint);
    // Within a pixel it is the rounding's.
    if (std::abs(wide - _wide) <= 1 && std::abs(high - _high) <= 1)
      return;
    _wide = wide;
    _high = high;
    [_stream updateConfiguration:configuration() completionHandler:nil];
  }

  void give() {
    const CVPixelBufferRef buffer = CMSampleBufferGetImageBuffer(_held);
    if (!buffer || CVPixelBufferLockBaseAddress(
                       buffer, kCVPixelBufferLock_ReadOnly) != kCVReturnSuccess)
      return;
    const int wide = static_cast<int>(CVPixelBufferGetWidth(buffer));
    const int high = static_cast<int>(CVPixelBufferGetHeight(buffer));
    int left = 0, top = 0, right = wide, bottom = high;
    if (const Content content = contentOf(_held); !CGRectIsNull(content.part)) {
      left = std::clamp(
          static_cast<int>(std::lround(CGRectGetMinX(content.part))), 0, wide);
      top = std::clamp(
          static_cast<int>(std::lround(CGRectGetMinY(content.part))), 0, high);
      right =
          std::clamp(static_cast<int>(std::lround(CGRectGetMaxX(content.part))),
                     left, wide);
      bottom =
          std::clamp(static_cast<int>(std::lround(CGRectGetMaxY(content.part))),
                     top, high);
    }
    PhScreenPixels pixels;
    pixels.stride = static_cast<int>(CVPixelBufferGetBytesPerRow(buffer));
    if (const auto *base =
            static_cast<const uint8_t *>(CVPixelBufferGetBaseAddress(buffer)))
      pixels.data = base + static_cast<size_t>(top) * pixels.stride +
                    static_cast<size_t>(left) * 4;
    pixels.width = right - left;
    pixels.height = bottom - top;
    std::shared_ptr<PhImage> image =
        phScreenPicture(pixels, _pacing.crop(), _pool);
    CVPixelBufferUnlockBaseAddress(buffer, kCVPixelBufferLock_ReadOnly);
    if (!image)
      return;
    _width = pixels.width;
    _height = pixels.height;
    const CMTime time = CMSampleBufferGetPresentationTimeStamp(_held);
    _listener(std::move(image),
              CMTIME_IS_NUMERIC(time)
                  ? static_cast<int64_t>(CMTimeGetSeconds(time) * 1e9)
                  : 0);
  }

  std::shared_ptr<FilterGrant> _grant;
  bool _cursor;
  PictureListener _listener;
  std::shared_ptr<Arrivals> _arrivals = std::make_shared<Arrivals>();
  PhScreenReceiver *_receiver = nil;
  SCStream *_stream = nil;
  double _pixelsPerPoint = 1.0;
  long _wide = 0, _high = 0;            // what the stream is asked for
  CGWindowID _window = kCGNullWindowID; // null of a screen
  // When to see whether the window is still there, if none of it came.
  Clock::time_point _lookNext = Clock::now() + kLookEvery;

  CMSampleBufferRef _held = nullptr;
  PhScreenPacing _pacing;
  PhVideoFramePool _pool;
  std::string _error;
  int _width = 0, _height = 0;
};

} // namespace

std::shared_ptr<PhScreenGrant>
PhScreenCapture::ask(const Request &request,
                     const std::function<bool()> &waiting, std::string &why) {
  @autoreleasepool {
    if (!request.token.empty()) {
      // Asking the system without the permission would open its question, over
      // and over: what was chosen counts as forgotten then.
      if (!CGPreflightScreenCaptureAccess())
        return nullptr;
      SCContentFilter *filter = filterOf(request.token, waiting, why);
      return filter
                 ? std::make_shared<FilterGrant>(filter, request.token, nullptr)
                 : nullptr;
    }
    auto use = std::make_shared<PickerUse>();
    SCContentFilter *filter = pick(waiting, why);
    return filter ? std::make_shared<FilterGrant>(filter, tokenOf(filter),
                                                  std::move(use))
                  : nullptr;
  }
}

std::unique_ptr<PhScreenCapture>
PhScreenCapture::open(std::shared_ptr<PhScreenGrant> grant, bool cursor,
                      PictureListener listener, std::string &why) {
  @autoreleasepool {
    auto filter = std::dynamic_pointer_cast<FilterGrant>(std::move(grant));
    if (!filter) {
      why = "Nothing was chosen to be captured.";
      return nullptr;
    }
    auto capture = std::make_unique<MacCapture>(std::move(filter), cursor,
                                                std::move(listener));
    if (!capture->start(why))
      return nullptr;
    return capture;
  }
}

#endif
