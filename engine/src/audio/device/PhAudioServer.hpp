#pragma once

#include "audio/device/PhAudioBackend.hpp"
#include "core/PhObject.hpp"
#include "core/PhSubsystem.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhAudioBus;
class PhAudioProgram;
class PhAudioSource;
class PhAudioTap;
class PhMusicalClock;
struct PhAudioBusConfig;
struct PhAudioRoute;
struct PhAudioTransport;
struct PhAudioOutputBinding;
struct PhAudioOutputInfo;
struct PhAudioInputBinding;
struct PhAudioInputInfo;

/**
 * @brief Audio output, mixer, and device-backend registry (subsystem)
 *
 * Opens one playback device through a PhAudioBackend and mixes every registered
 * PhAudioSource in its callback. The miniaudio backend is builtin and default;
 * plugins register others (ASIO), which is the whole reason the backend is a
 * seam rather than a call.
 *
 * When no device can be opened (headless / CI) the mix is still rendered, on a
 * clock of the server's own, and goes nowhere. Sources keep time by being
 * read and a tap fills only when its bus is mixed, so a machine with no sound
 * card plays movies and sends a stream's sound exactly as one with a card.
 */
class PH_API PhAudioServer : public PhSubsystem {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAudioServer();
  ~PhAudioServer() override;

  PhAudioServer(const PhAudioServer &) = delete;
  PhAudioServer &operator=(const PhAudioServer &) = delete;
  PhAudioServer(PhAudioServer &&) = delete;
  PhAudioServer &operator=(PhAudioServer &&) = delete;

  bool initialize() override;
  void finalize() override;

  // Backend registry. Every registered backend is live at once, and a device
  // is named with its backend: "backend:local". Unlike the ML backends there is
  // no default backend to switch between -- the laptop's own output and an
  // interface on a driver model only a plugin speaks are in use together.
  //
  // Registering the backend that the output device's id names moves the output
  // onto it; unregistering the one in use falls back to the default device.
  void registerBackend(const std::shared_ptr<PhAudioBackend> &backend);
  void unregisterBackend(const std::string &name);
  bool hasBackend(const std::string &name) const;
  PhAudioBackend *findBackend(const std::string &name) const;
  std::vector<std::string> backendNames() const;

  // The id of one backend's device, as devices() spells it. An empty
  // `local` is that backend's own default device. Here because the server is
  // the only place a device id is put together or taken apart: a backend sees
  // local ids and nothing else.
  static std::string makeDeviceId(const std::string &backend,
                                  const std::string &local = {});

  // Open the device `desc.deviceId` names. The one entry point to the device
  // layer, for capture as much as for playback (PhMicrophoneResource).
  //
  // An empty id is the system default: the first backend, in registration
  // order, that has one. So is any id that cannot be opened -- not attached,
  // refused, or belonging to a backend that is not loaded -- with a warning
  // that says which. Null only when no backend could open anything.
  std::unique_ptr<PhAudioDevice>
  openDevice(const PhAudioDeviceDesc &desc) const;

  // Register / unregister a persistent source for mixing. Thread-safe: every
  // scene runtime adds and removes its own from its own thread. The caller
  // retains ownership and must removeSource() before destroying it.
  //
  // removeSource() returns once the mix has stopped reading the source -- it
  // outwaits a block that is in progress -- so destroying it straight
  // afterwards is safe. Without that, the block already under way would still
  // be inside the source's read() when its memory went.
  //
  // A source names its bus, and the name is looked up again whenever the mix
  // changes: empty is the master mix, and so is a name no bus has (with a
  // warning) until a bus of that name is declared. A source is on exactly one
  // bus, because reading a pull-based source twice consumes it twice; adding
  // it again is how it changes which.
  void addSource(PhAudioSource *source);
  void addSource(PhAudioSource *source, const std::string &busName);
  void removeSource(PhAudioSource *source);

  // Fire-and-forget playback: the server owns the voice and drops it once it
  // reports isFinished(). Used for short clips (PhAudioClipResource).
  void playOneShot(std::shared_ptr<PhAudioSource> voice);
  void playOneShot(std::shared_ptr<PhAudioSource> voice,
                   const std::string &busName);

  // Listen to a bus, by name and with the same late lookup as a source. The
  // caller owns the tap and must removeTap() before destroying it; like
  // removeSource(), that returns once nothing is writing the tap any more. A
  // bus is rendered once however many taps it has, and each is written what the
  // bus produced after its programs and gain.
  void addTap(PhAudioTap *tap, const std::string &busName = {});
  void removeTap(PhAudioTap *tap);

  // Play a patch on a bus, by name and with the same late lookup as a source;
  // adding it again moves it to another. The bus sums its sources, then what
  // the programs with a sound of their own add, and then those that work on the
  // bus have it in the order they were added.
  //
  // removeProgram() ends it and returns at once: what is left of it is a few
  // milliseconds, which the mixer keeps it for.
  void addProgram(std::shared_ptr<PhAudioProgram> program,
                  const std::string &busName = {});
  void removeProgram(const std::shared_ptr<PhAudioProgram> &program);
  // How many are playing, those that are ending left out.
  size_t programCount() const;

  // Buses. The master bus always exists and is what reaches the speakers. A
  // bus exists so that what leaves the machine and what the operator hears can
  // differ, and so an output can be handed a specific mix.
  //
  // The project declares its buses with setBusLayout() (PhAudioMixSettings).
  // bus(name) is the programmatic way to make one, for a test or a script.
  PhAudioBus *masterBus() const;
  PhAudioBus *bus(const std::string &name);
  PhAudioBus *findBus(const std::string &name) const;
  std::vector<std::string> busNames() const;
  // The master bus cannot be removed; what named another bus is heard on the
  // master mix from then on.
  void removeBus(const std::string &name);
  // Republish the mix after editing a bus in place (gain, width).
  void busChanged();

  // The buses the project has, replacing whatever the last call declared.
  // Buses made with bus(name) are left alone.
  void setBusLayout(const std::vector<PhAudioBusConfig> &layout);

  // How wide the bus a name resolves to is right now.
  int busChannels(const std::string &name) const;

  // The project's patch: which bus goes to which channels of which output.
  // The master mix goes to the main output's first channels unless a route
  // says where on it it goes; nothing else reaches a device without one.
  void setRoutes(const std::vector<PhAudioRoute> &routes);
  std::vector<PhAudioRoute> routes() const;

  // The outputs besides the main one, by name. The project declares them; a
  // route names one to send a bus to it. Each is a device of its own, on a
  // clock of its own, fed from the mix across the two (PhAudioOutputLink).
  void setOutputNames(const std::vector<std::string> &names);
  // Which device each of those is on this machine. An output this says
  // nothing about, or whose device is not attached, is not open: there is no
  // default to stand in for it, the default being where the main output is.
  void setOutputDevices(const std::vector<PhAudioOutputBinding> &bindings);
  // Every output as it stands: the main one first, under the empty name.
  std::vector<PhAudioOutputInfo> outputs() const;

  // Listen to an input. Each block the input's device captures is handed to
  // the listener on that device's thread: a PhAudioBlock with only its input
  // side set, as wide as the device and at the mix's sample rate.
  //
  // An input is named, like a bus, and which device it is here comes from what
  // this machine said (setInputDevices) -- looked up again whenever that
  // changes, so a listener is moved to the new device without knowing. An
  // input this machine said nothing about is the default recording device. One
  // whose device is not attached hears nothing until it is.
  //
  // A device is opened once however many listen -- and not at all when it is
  // already open as an output: that stream is then open both ways (duplex),
  // and the input is what it records. On the main output that is the mix's
  // own clock, and the block is handed over with PhAudioBlock::withMix, from
  // the thread rendering the mix, ahead of the block it is in.
  // removeInputListener() returns
  // once the listener is not being called and will not be again.
  void addInputListener(PhAudioCallback *listener, const std::string &input);
  void removeInputListener(PhAudioCallback *listener);
  // Which device each input is on this machine.
  void setInputDevices(const std::vector<PhAudioInputBinding> &bindings);
  // An input as it stands, and how loud each channel of its device is.
  PhAudioInputInfo getInput(const std::string &input) const;
  std::vector<float> getInputLevels(const std::string &input) const;

  // Look once at whether the devices are still the ones asked for: reopen what
  // has stopped, and take back what was unplugged and is attached again. The
  // server does this by itself every second once the engine has started it;
  // this is the same look, for whoever cannot wait or has no engine running.
  void checkDevices();

  // The settings window of the driver an output is on (empty = the main
  // one), for a driver model that has one. False when it has none, or the
  // output is not on the device it was told to use.
  bool showControlPanel(const std::string &output = {});

  // How many channels the main output's device has, which is what a route's
  // channel counts into. 0 with no device. Not channels(): that is how wide
  // the master mix is.
  int outputChannels() const;

  // Peak levels right now, linear. Of what an output is being sent, channel by
  // channel (empty = the main one), and of one bus (empty = master). For a
  // page that shows them and for asking whether sound is actually leaving the
  // machine.
  std::vector<float> getOutputLevels(const std::string &output = {}) const;
  std::vector<float> getBusLevels(const std::string &name) const;

  // A short quiet tone on one channel of an output, past the mix and the
  // routes: the way to find out which speaker a channel is. Stops by itself.
  void playTestTone(int channel, double seconds = 1.5,
                    const std::string &output = {});

  // Changes when a bus appears, goes away or changes width -- the things a
  // consumer that sized a tap from a bus has to notice. Not when a gain moves.
  uint64_t mixLayoutVersion() const;

  // Render one block of the whole mix into `output` (interleaved, `channels`),
  // returning the frames produced. Adds to what is there.
  //
  // The mixer is not the device's: an output with its own hardware clock (SDI)
  // asks for audio on that clock, and a headless render has no callback at all.
  // The open device is one caller of this. Realtime-safe, and must be driven by
  // one thread at a time.
  int renderMix(float *output, int frames, int channels);

  // ── The mix clock ─────────────────────────────────────────────────────────
  // How much sound has been mixed, in seconds. Everything that has to start
  // together counts on this (PhTransport::playAt): it is the speakers' own
  // clock, moved only by rendering a block -- on the device or on the idle
  // clock -- so two sounds started on it cannot drift apart.
  //
  // Smooth between blocks: the last block is taken to play out over its own
  // length, so a 60fps reader sees it move evenly, and it never runs past what
  // has been rendered. Any thread.
  double mixTime() const;

  // The tempo, the bars and the beats, counted on it.
  PhMusicalClock &music() const;

  // The first frame of the block being rendered, for a source inside read()
  // that has to know where in its block a moment falls. Outside a render, the
  // first frame of the next block. Frames at sampleRate().
  int64_t mixFrame() const;

  // The music of the block being rendered, for a source inside read(). Only
  // there: it is the audio thread's.
  const PhAudioTransport &blockMusic() const;

  // The frame for something that happens this moment and is to be heard at
  // once, a key that is pressed: a block after what is heard now. Always the
  // same wait, so that what is played evenly is heard evenly; the next block
  // to be rendered has it, wherever the moment falls. Any thread.
  int64_t liveFrame() const;

  bool isDeviceOpen() const;
  // Whether the devices have been opened yet: that is put off until something
  // is first to be heard -- a source, a tap, an input listened to, a test
  // tone, or a caller asking for the device. Before, a device or format set is
  // remembered, and format() answers what was asked for.
  bool isOpened() const;

  // The open output device, or null in silent mode. Read-only access for
  // whoever needs to ask what is actually running -- a settings panel, or a
  // null device a caller drives by hand.
  PhAudioDevice *outputDevice() const;

  // What the mixer runs at. Sources produce samples at these values; the rate
  // is whatever the open device settled on and the channel count is how wide
  // the master mix is, so nothing downstream may bake either in. The device
  // may have more channels than this: see outputChannels().
  const PhAudioFormat &format() const;

  // Ask for a different one. Reopens the output device, which may settle on
  // something else, so read format() back rather than assuming this took.
  void setFormat(const PhAudioFormat &format);

  // Which device to open, as an id from devices(). Empty means the system
  // default. Reopens the output device.
  void setOutputDeviceId(const std::string &deviceId);
  const std::string &outputDeviceId() const;

  // What every backend can open right now. The ids are what
  // setOutputDeviceId() and PhAudioDeviceDesc::deviceId take, and they survive
  // a restart, so they are also what a settings file keeps.
  std::vector<PhAudioDeviceInfo> getDevices(PhAudioDirection direction) const;
  std::vector<PhAudioDeviceInfo> outputDevices() const;
  std::vector<PhAudioDeviceInfo> inputDevices() const;

  // Which device the mix is going to, or empty in silent mode. Reads the open
  // device, not the request: the two differ when the named one is unplugged.
  std::string outputDeviceName() const;

  int sampleRate() const { return format().sampleRate; }
  int channels() const { return format().channels; }
};
