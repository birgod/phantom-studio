#pragma once

// The sample layouts a driver hands its channels in, of the ones this plugin
// reads and writes. Little-endian only: the big-endian half of the driver
// model's list is for machines the engine does not run on, and DSD is not
// something a mixer of floats can carry.
//
// Named here rather than taken from the SDK, so that everything that works on
// samples can be built and tested where the SDK is not.
enum class PhAsioSampleType {
  Unsupported,
  Int16,
  Int24, // three bytes a sample, packed
  Int32,
  Float32,
  Float64,
  // 32-bit containers of which the low 16 / 18 / 20 / 24 bits are the sample.
  Int32_16,
  Int32_18,
  Int32_20,
  Int32_24,
};

int phAsioBytesPerSample(PhAsioSampleType type);

// One channel of a driver's buffer to every `stride`-th float of an
// interleaved block, and back. A driver's buffers are one per channel; the
// engine's are interleaved.
void phAsioToFloat(PhAsioSampleType type, const void *source, float *target,
                   int stride, int frames);
void phAsioFromFloat(PhAsioSampleType type, const float *source, int stride,
                     void *target, int frames);

// How long a block to ask a driver for, of the ones it offers. `wanted` is
// what the settings ask for (0 = no opinion, which is the driver's preferred
// size); the answer is the nearest size the driver actually has.
//
// A driver describes its sizes as a range and a step: `granularity` is the
// step, -1 means powers of two, and 0 means there is only the preferred one.
int phAsioPickBufferSize(int wanted, int minimum, int maximum, int preferred,
                         int granularity);
