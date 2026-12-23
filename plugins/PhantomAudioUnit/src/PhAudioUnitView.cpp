#include "PhAudioUnitView.hpp"

#include <algorithm>
#include <cstdlib>

#import <AppKit/AppKit.h>
#import <AudioUnit/AUCocoaUIView.h>
#import <CoreAudioKit/CoreAudioKit.h>

namespace {

// Out of the bundle the unit names. Nil when it has none.
NSView *viewOf(AudioUnit unit) {
  UInt32 size = 0;
  Boolean writable = false;
  if (AudioUnitGetPropertyInfo(unit, kAudioUnitProperty_CocoaUI,
                               kAudioUnitScope_Global, 0, &size,
                               &writable) != noErr ||
      size < sizeof(AudioUnitCocoaViewInfo))
    return nil;
  auto *info = static_cast<AudioUnitCocoaViewInfo *>(std::calloc(1, size));
  if (AudioUnitGetProperty(unit, kAudioUnitProperty_CocoaUI,
                           kAudioUnitScope_Global, 0, info, &size) != noErr) {
    std::free(info);
    return nil;
  }
  NSURL *url = CFBridgingRelease(info->mCocoaAUViewBundleLocation);
  NSString *name = nil;
  // It may offer several; the first is the one to show.
  const size_t classes = (size - sizeof(CFURLRef)) / sizeof(CFStringRef);
  for (size_t i = 0; i < classes; ++i) {
    NSString *each = CFBridgingRelease(info->mCocoaAUViewClass[i]);
    if (i == 0)
      name = each;
  }
  std::free(info);
  if (!url || !name)
    return nil;
  const Class factory = [[NSBundle bundleWithURL:url] classNamed:name];
  if (![factory conformsToProtocol:@protocol(AUCocoaUIBase)])
    return nil;
  return [[[factory alloc] init] uiViewForAudioUnit:unit
                                           withSize:NSMakeSize(0, 0)];
}

} // namespace

struct PhAudioUnitView::Impl {
  NSView *view = nil;
  bool resizable = false;
};

PhAudioUnitView::PhAudioUnitView(AudioUnit unit, void *parent)
    : _impl(std::make_unique<Impl>()) {
  @autoreleasepool {
    @try {
      NSView *view = viewOf(unit);
      if (!view) {
        view = [[AUGenericView alloc] initWithAudioUnit:unit];
        // It counts on what is behind it, which is black here.
        view.wantsLayer = YES;
        view.layer.backgroundColor = NSColor.windowBackgroundColor.CGColor;
      }
      if (!view || !parent)
        return;
      _impl->resizable = (view.autoresizingMask &
                          (NSViewWidthSizable | NSViewHeightSizable)) != 0;
      // resize() does it. The window follows the view, and with the view
      // following the window by itself there would be no end to it.
      view.autoresizingMask = NSViewNotSizable;
      [view setFrameOrigin:NSMakePoint(0, 0)];
      [(__bridge NSView *)parent addSubview:view];
      _impl->view = view;
    } @catch (NSException *) {
      _impl->view = nil;
    }
  }
}

PhAudioUnitView::~PhAudioUnitView() {
  @autoreleasepool {
    [_impl->view removeFromSuperview];
    _impl->view = nil;
  }
}

bool PhAudioUnitView::isOpen() const { return _impl->view != nil; }

PhAudioPluginSize PhAudioUnitView::size() const {
  if (!_impl->view)
    return {};
  const NSSize size = _impl->view.frame.size;
  return {static_cast<int>(size.width), static_cast<int>(size.height)};
}

bool PhAudioUnitView::isResizable() const { return _impl->resizable; }

void PhAudioUnitView::resize(PhAudioPluginSize size) {
  [_impl->view setFrameSize:NSMakeSize(std::max(size.width, 1),
                                       std::max(size.height, 1))];
}
