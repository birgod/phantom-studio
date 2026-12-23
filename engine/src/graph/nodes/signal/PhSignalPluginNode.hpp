#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "graph/PhSignalSettingsNode.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <span>
#include <string>
#include <vector>

class PhAudioPluginResource;

// An instrument or effect made for other programs, in the graph: the notes and
// the sound go to it, and its sound comes out. The knobs named have pins, for
// the values of the graph to turn, and so do the outputs named beyond the
// first and the inputs beyond the sidechain. In a Voices it is there once for
// each voice.
class PH_API PhSignalPluginNode : public PhSignalSettingsNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
  bool _compensate = true;

public:
  PhSignalPluginNode();
  ~PhSignalPluginNode() override;

  PhRef<PhAudioPluginResource> plugin() const;
  void setPlugin(PhRef<PhAudioPluginResource> plugin);

  std::vector<std::string> knobs() const;
  void setKnobs(const std::vector<std::string> &knobs);
  // Another one, chosen from a list. There is nothing to read back.
  std::string addKnob() const { return {}; }
  void setAddKnob(const std::string &knob);
  std::string knobOptions() const;

  std::vector<std::string> moreInputs() const;
  void setMoreInputs(const std::vector<std::string> &inputs);
  std::string addInput() const { return {}; }
  void setAddInput(const std::string &input);
  std::string inputOptions() const;

  std::vector<std::string> moreOutputs() const;
  void setMoreOutputs(const std::vector<std::string> &outputs);
  std::string addOutput() const { return {}; }
  void setAddOutput(const std::string &output);
  std::string outputOptions() const;

  float mix() const { return setting(0); }
  void setMix(float mix) { setSetting(0, mix, 0.0f, 1.0f, "mix"); }
  float volume() const { return setting(1); }
  void setVolume(float decibels) {
    setSetting(1, decibels, -60.0f, 24.0f, "volume");
  }

  // Whether what is wired around it waits for it.
  bool isCompensated() const { return _compensate; }
  void setCompensate(bool compensate);

  PhDiagnostic status() const;

  void process() override;

  int latency(const PhAudioProcessSetup &setup) const override;
  std::unique_ptr<PhAudioProcessor>
  createProcessor(const PhAudioProcessSetup &setup) const override;
  int outputPortChannels(int output, std::span<const int> inputs,
                         int deviceChannels) const override;
  uint64_t processorSignature() const override;
};
