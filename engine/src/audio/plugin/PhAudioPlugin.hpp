#pragma once

#include "audio/dsp/PhAudioEvents.hpp"
#include "core/PhProvider.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <vector>

// Instruments and effects made for other programs (CLAP, VST3, Audio Unit),
// whatever format they come in. A plugin of ours brings a format
// (PhAudioPluginFormat); the engine finds what there is
// (PhAudioPluginLibrary), runs it (PhAudioPluginInstance) and shows its window.

// One that can be opened.
struct PhAudioPluginInfo {
  std::string format; // PhAudioPluginFormat::name()
  std::string id;     // its maker's name for it, the same on every machine
  std::string path;   // where it is here; empty when the system knows
  std::string name;
  std::string vendor;
  std::string version;
  bool instrument = false; // plays notes, rather than works on a sound

  // What a project keeps: "CLAP:com.maker.synth".
  std::string key() const { return format + ":" + id; }
};

// A knob of one. Its values are what the plugin counts in: often 0 to 1.
struct PhAudioPluginParameter {
  uint32_t id = 0;
  std::string name;
  std::string group; // "Filter/Envelope"; may be empty
  double least = 0.0;
  double most = 1.0;
  double initial = 0.0;
  // From one end to the other in so many steps; 0 is any number.
  int steps = 0;
  bool readOnly = false; // a meter
};

struct PhAudioPluginChange {
  uint32_t id = 0;
  double value = 0.0;
};

struct PhAudioPluginSetup {
  int sampleRate = 48000;
  int blockSize = 128; // no block is longer

  bool operator==(const PhAudioPluginSetup &) const = default;
};

// An output beyond the first, the snare of a drum machine; or an input beyond
// the sidechain, one of the voices a vocoder is sung by.
struct PhAudioPluginBus {
  std::string name;
  int channels = 0;

  bool operator==(const PhAudioPluginBus &) const = default;
};

// How many channels go in and come out.
struct PhAudioPluginShape {
  int inputs = 0;
  int sidechain = 0;
  int outputs = 0;
  std::vector<PhAudioPluginBus> further = {};
  std::vector<PhAudioPluginBus> furtherInputs = {};

  // The channels of all outputs, one output after the other.
  int made() const {
    int channels = outputs;
    for (const PhAudioPluginBus &each : further)
      channels += each.channels;
    return channels;
  }

  // The channels of the further inputs, one input after the other.
  int taken() const {
    int channels = 0;
    for (const PhAudioPluginBus &each : furtherInputs)
      channels += each.channels;
    return channels;
  }

  bool operator==(const PhAudioPluginShape &) const = default;
};

// Where the audio thread leaves what a plugin's own knobs did.
class PhAudioPluginReports {
public:
  virtual ~PhAudioPluginReports() = default;
  virtual void moved(uint32_t id, double value) = 0;
};

struct PhAudioPluginBlock {
  const float *const *input = nullptr; // shape().inputs of them
  const float *const *sidechain = nullptr;
  // shape().taken(). Null, where nobody gives any, is silence.
  const float *const *furtherInput = nullptr;
  // shape().made(), silent as they come. Those of a further output are null
  // where nobody hears it.
  float *const *output = nullptr;
  // How many there are of each, for whoever cannot know that the shape is still
  // the one they were made for.
  int inputs = 0;
  int sidechains = 0;
  int furtherInputs = 0;
  int outputs = 0;
  int frames = 0;
  const PhAudioEventList *notes = nullptr;
  PhAudioEventList *played = nullptr;           // what it plays itself
  std::span<const PhAudioPluginChange> changes; // before the first frame
  PhAudioTransport transport;
  int sampleRate = 48000;
  PhAudioPluginReports *reports = nullptr;
};

struct PhAudioPluginSize {
  int width = 0;
  int height = 0;
};

// What a plugin tells whoever runs it. On the main thread, from any call of
// PhAudioPlugin's or from its window.
class PhAudioPluginHost {
public:
  virtual ~PhAudioPluginHost() = default;
  // By hand, in its window.
  virtual void parameterMoved(uint32_t id, double value) = 0;
  // Something of state() that is no parameter.
  virtual void stateChanged() = 0;
  // Which parameters there are, or all of their values: another preset.
  virtual void parametersChanged() = 0;
  // It has to be stopped and started again to go on.
  virtual void restartNeeded() = 0;
  virtual void editorResized(PhAudioPluginSize size) = 0;
};

/**
 * @brief One plugin, open
 *
 * Its calls are for the main thread, but for process() and silence(). They
 * never overlap start(), stop() or apply(); the others may run while it
 * processes, which all three formats allow for.
 */
class PH_API PhAudioPlugin {
public:
  virtual ~PhAudioPlugin() = default;

  virtual PhAudioPluginShape shape() const = 0;

  // Not those a plugin hides. Of a set order.
  virtual std::vector<PhAudioPluginParameter> parameters() const = 0;
  virtual double value(uint32_t id) const = 0;
  // As the plugin writes it: "440 Hz".
  virtual std::string text(uint32_t id, double value) const = 0;
  // Turns knobs while nothing plays.
  virtual void apply(std::span<const PhAudioPluginChange> changes) = 0;
  // It has something to say that it says in process() or apply() only.
  virtual bool wantsApply() const { return false; }

  virtual bool start(const PhAudioPluginSetup &setup) = 0;
  virtual void stop() = 0;
  // Frames what goes in comes out later. Known once started.
  virtual int latency() const { return 0; }

  virtual std::vector<uint8_t> state() const = 0;
  virtual bool setState(std::span<const uint8_t> state) = 0;

  // Its own window's content, in `parent`: an NSView*, or an HWND.
  virtual bool hasEditor() const { return false; }
  virtual bool openEditor(void *parent) {
    (void)parent;
    return false;
  }
  virtual void closeEditor() {}
  virtual PhAudioPluginSize editorSize() const { return {}; }
  virtual bool isEditorResizable() const { return false; }
  // As near to it as the plugin can be.
  virtual PhAudioPluginSize resizeEditor(PhAudioPluginSize size) {
    return size;
  }

  // Now and then, for what it puts off to the main thread.
  virtual void idle() {}

  // Audio thread; realtime-safe as far as the plugin is.
  virtual void process(const PhAudioPluginBlock &block) = 0;
  // Audio thread: every note and echo ends here.
  virtual void silence() = 0;
};

// Where there may be plugins: a file, or whatever a format knows one by.
struct PhAudioPluginCandidate {
  std::string path;
  // Another when what is there is another: it is looked into again.
  std::string stamp;
};

/**
 * @brief A kind of plugin
 *
 * On the main thread. Looking into one runs its code, which may take a while,
 * or the whole program down with it.
 */
class PH_API PhAudioPluginFormat : public PhProvider {
public:
  static constexpr std::string_view kKind = "audio-plugin";

  // Without running anything of theirs.
  virtual std::vector<PhAudioPluginCandidate> candidates() const = 0;
  virtual std::vector<PhAudioPluginInfo> look(const std::string &path) = 0;
  // Null when it cannot be opened, and `why`. `host` outlives it.
  virtual std::unique_ptr<PhAudioPlugin> open(const PhAudioPluginInfo &info,
                                              PhAudioPluginHost &host,
                                              std::string &why) = 0;
  // Whether look() runs any code of theirs. If so it is asked in a process of
  // its own where that can be (PhAudioPluginLooker), by another of this format.
  virtual bool runsThemToLook() const { return true; }

  // Those in `folders` (and the folders in them) whose name ends in
  // `extension`, files or bundles.
  static std::vector<PhAudioPluginCandidate>
  find(std::span<const std::string> folders, std::string_view extension);
};
