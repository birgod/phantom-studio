#pragma once

#include <core/PhRef.hpp>
#include <graph/PhSignalSettingsNode.hpp>

#include <memory>

class PhMidiDeviceResource;

// What is played on a device, into the graph as notes: each on the sample it
// was played at, a block of the sound card later, and not on a frame of the
// picture.
class PhMidiToNotesNode : public PhSignalSettingsNode {
public:
  PhMidiToNotesNode();
  ~PhMidiToNotesNode() override;

  PhRef<PhMidiDeviceResource> device() const;
  void setDevice(PhRef<PhMidiDeviceResource> device);
  // 1 to 16; 0 is any.
  int channel() const { return static_cast<int>(setting(0)); }
  void setChannel(int channel) {
    setSetting(0, static_cast<float>(channel), 0.0f, 16.0f, "channel");
  }
  // The instrument has a channel for each note (MPE), so that each is bent and
  // pressed by itself; what it says on the first is for all of them.
  bool expressive() const { return setting(1) != 0.0f; }
  void setExpressive(bool expressive) {
    setSetting(1, expressive ? 1.0f : 0.0f, 0.0f, 1.0f, "expressive");
  }

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  uint64_t processorSignature() const override;

private:
  PhRef<PhMidiDeviceResource> _device;
};

// Notes of the graph, played on a device: each sent as it would be heard from
// the speakers.
class PhNotesToMidiNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhNotesToMidiNode();
  ~PhNotesToMidiNode() override;

  PhRef<PhMidiDeviceResource> device() const;
  void setDevice(PhRef<PhMidiDeviceResource> device);
  // 1 to 16; 0 is that of each note.
  int channel() const;
  void setChannel(int channel);

  void process() override {}

  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  bool isListener() const override { return true; }

protected:
  void onStart() override;
  void onStop() override;
};
