#pragma once

#include "audio/dsp/PhAudioChain.hpp"
#include "audio/dsp/PhAudioProcessor.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

/**
 * @brief A chain that runs on the frequencies of a sound
 *
 * What the chain takes for a block of sound is a spectrum (PhAudioOverlap): its
 * frames are the bins, from the lowest up, and of every channel that comes in
 * there are two, its real parts and its imaginary ones. It runs once a hop.
 * What it gives is taken the same way, and is sound again outside.
 *
 * It is late by the length of a spectrum.
 */
class PH_API PhAudioSpectralProcessor : public PhAudioProcessor {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  // The setup of a chain for this, and of the processors in it.
  static PhAudioProcessSetup insideOf(const PhAudioProcessSetup &setup,
                                      int size, int overlap);

  PhAudioSpectralProcessor(std::unique_ptr<PhAudioChain> chain, int size,
                           int overlap);
  ~PhAudioSpectralProcessor() override;

  void prepare(const PhAudioProcessSetup &setup) override;
  void process(const PhAudioProcessBlock &block) override;
  void reset() override;
  void takeOver(PhAudioProcessor &previous) override;
};
