#pragma once

// Which way audio flows through a device. A device opened for one direction
// leaves the other pointer null in its callback.
//
// Duplex is one device open both ways: what it records and what it plays
// arrive in the same callback, on the same clock, the same number of frames
// long. It is not a way to open two devices at once -- two devices are two
// clocks whatever box they share, and meet across a PhAudioClockBridge.
enum class PhAudioDirection {
  Playback,
  Capture,
  Duplex,
};

// What a device runs at.
//
// Interleaved 32-bit float is the only sample type the engine carries: format
// conversion belongs to the backend, at the device edge, so nothing upstream
// ever branches on a sample type.
struct PhAudioFormat {
  int sampleRate = 48000;
  // As a request: the width wanted of a device that has none of its own (the
  // null device, a virtual one). Hardware has the channels it has, opens all
  // of them, and says how many in what it reports back.
  int channels = 2;

  // Preferred frames per callback; 0 asks the backend for its own choice.
  // A device may call back with a different count regardless -- a host's
  // server sets its own quantum -- so this buys latency, not a guarantee.
  // Fixed-size processing is imposed upstream by the DSP side.
  int blockSize = 0;

  bool operator==(const PhAudioFormat &) const = default;
};
