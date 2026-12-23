#pragma once

#include <audio/plugin/PhAudioPlugin.hpp>

#include <memory>

#include <AudioToolbox/AudioToolbox.h>

// What a unit shows in a window: its own view, or the sliders macOS makes for
// one that has none. Main thread only.
class PhAudioUnitView {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAudioUnitView(AudioUnit unit, void *parent); // an NSView*
  ~PhAudioUnitView();
  PhAudioUnitView(const PhAudioUnitView &) = delete;
  PhAudioUnitView &operator=(const PhAudioUnitView &) = delete;

  bool isOpen() const;
  PhAudioPluginSize size() const;
  bool isResizable() const;
  void resize(PhAudioPluginSize size);
};
