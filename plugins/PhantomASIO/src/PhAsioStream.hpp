#pragma once

#include <audio/device/PhAudioBackend.hpp>
#include "PhAsioSamples.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// What a driver calls back with. PhAsioStream implements it.
class PhAsioDriverSink {
public:
  virtual ~PhAsioDriverSink() = default;

  // The driver's own thread. Half `half` of every buffer is the one whose
  // inputs are filled and whose outputs are to be written.
  virtual void bufferSwitch(int half) = 0;

  // The driver wants to be closed and opened again: its buffer size or clock
  // was changed in its own settings window, or it was unplugged.
  virtual void resetRequested() = 0;
  virtual void sampleRateChanged(double rate) = 0;
};

// The calls a stream makes on a driver, in the stream's own terms.
//
// PhAsioHost implements it over a real driver, and takes each call to the one
// thread that driver lives on. A test implements it over nothing -- which is
// what lets the order a driver is spoken to in, and everything done with its
// buffers, be checked on a machine that has never seen one.
class PhAsioDriver {
public:
  struct BufferSizes {
    int minimum = 0;
    int maximum = 0;
    int preferred = 0;
    int granularity = 0;
  };

  // One channel to bring up, and where its two buffer halves are once it is.
  struct Channel {
    bool input = false;
    int index = 0;
    void *halves[2] = {nullptr, nullptr};
  };

  virtual ~PhAsioDriver() = default;

  virtual std::string name() const = 0;
  virtual bool channelCounts(int *inputs, int *outputs) = 0;
  virtual bool bufferSizes(BufferSizes *sizes) = 0;

  // 0 from sampleRate() is a driver with no clock: slaved to an input that
  // carries no signal.
  virtual bool canSampleRate(double rate) = 0;
  virtual double sampleRate() = 0;
  virtual bool setSampleRate(double rate) = 0;

  // Allocates `frames`-long buffers for exactly these channels and fills in
  // their halves. From here until disposeBuffers() the driver may call `sink`.
  virtual bool createBuffers(std::vector<Channel> &channels, int frames,
                             PhAsioDriverSink *sink) = 0;
  virtual void disposeBuffers() = 0;
  // Valid once the buffers exist: drivers answer for a channel's layout only
  // after it has been brought up.
  virtual PhAsioSampleType sampleType(bool input, int index) = 0;

  virtual bool start() = 0;
  virtual void stop() = 0;

  // From inside bufferSwitch(), on the driver's thread: the outputs are
  // written. False from a driver that has no use for being told.
  virtual bool outputReady() = 0;

  // Why the last call failed, in the driver's words.
  virtual std::string errorMessage() = 0;

  // The stream has stopped using it and is about to let go. Whoever is
  // waiting to load a driver may wait for this one to finish closing, rather
  // than be told one is in use.
  virtual void retire() {}
};

/**
 * @brief One open driver, as an audio device
 *
 * A driver is one device with one clock: its inputs and outputs arrive in one
 * callback, as a buffer per channel, in whatever layout each channel has.
 * This lays them out the way the engine carries audio -- interleaved float --
 * calls the device's callback, and puts the result back.
 *
 * It opens every channel the driver has in the direction it is asked for. An
 * interface with twelve outputs is twelve channels of one device, which is
 * the reason to be on this driver model at all.
 */
class PhAsioStream : public PhAudioDevice, private PhAsioDriverSink {
public:
  // Null, with `error` saying why. The driver is let go either way.
  static std::unique_ptr<PhAsioStream>
  open(std::unique_ptr<PhAsioDriver> driver, const PhAudioDeviceDesc &desc,
       std::string *error);

  ~PhAsioStream() override;

  PhAsioStream(const PhAsioStream &) = delete;
  PhAsioStream &operator=(const PhAsioStream &) = delete;

  bool isOpen() const override { return _open; }
  const PhAudioFormat &format() const override { return _format; }
  int inputChannels() const override { return _inputs; }
  std::string name() const override { return _name; }

  // The driver asked to be reset, changed rate under the stream, or has
  // stopped asking for blocks. Whoever holds the device opens it again.
  bool isLost() const override;
  void silence() override;

private:
  PhAsioStream(std::unique_ptr<PhAsioDriver> driver, PhAudioCallback *callback);
  bool begin(const PhAudioDeviceDesc &desc, std::string *error);

  void bufferSwitch(int half) override;
  void resetRequested() override;
  void sampleRateChanged(double rate) override;

  std::unique_ptr<PhAsioDriver> _driver;
  std::string _name;
  bool _open = false;
  PhAudioFormat _format;
  int _inputs = 0;
  int _outputs = 0;

  // Inputs first, then outputs, each with its layout. Fixed before the driver
  // is started, so its thread reads them without a lock.
  std::vector<PhAsioDriver::Channel> _channels;
  std::vector<PhAsioSampleType> _types;
  std::vector<float> _input;
  std::vector<float> _output;

  // Null once silenced, and `_calling` counts the blocks under way, so that
  // silencing can wait out one that has already begun.
  std::atomic<PhAudioCallback *> _callback;
  std::atomic<int> _calling{0};
  std::atomic<bool> _reset{false};
  std::atomic<int64_t> _lastBlock{0};
  // The driver's thread only.
  bool _outputReady = true;
};
