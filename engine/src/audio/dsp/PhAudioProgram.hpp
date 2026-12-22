#pragma once

#include "audio/dsp/PhAudioEvents.hpp"
#include "reflection/PhApi.hpp"

#include <memory>

class PhAudioChain;

/**
 * @brief One patch's part in a bus, for as long as it plays
 *
 * A chain is immutable and lives from one edit to the next; this is what stays.
 * Whoever compiles a patch holds one, adds it to the mixer
 * (PhAudioServer::addProgram) and publishes each new chain into it. Any number
 * play on one bus, none knowing of the others.
 *
 * What a chain does to the bus follows from what it reads: one that takes the
 * bus as its input replaces it with what it made of it, and one that does not
 * is a sound of its own and is added.
 *
 * **Changing chains is not heard.** Steps found in both go on where they were
 * (PhAudioChain::takeOver), and what difference is left between the last frame
 * of the old and the first of the new is let out over a few milliseconds. The
 * end is the same: a patch that is taken away glides to where the bus is
 * without it. The beginning is not touched, as an attack is part of a sound.
 */
class PH_API PhAudioProgram {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhAudioProgram();
  ~PhAudioProgram();

  PhAudioProgram(const PhAudioProgram &) = delete;
  PhAudioProgram &operator=(const PhAudioProgram &) = delete;

  // ── Control thread ────────────────────────────────────────────────────────

  // Play `chain`, prepared, from the next block on. Null is an empty one, which
  // leaves the bus alone.
  void publish(std::unique_ptr<PhAudioChain> chain);
  // Play no more. Nothing published afterwards is heard.
  void end();

  // Any thread. Whether it has ended and the last of it is out.
  bool isFinished() const;

  // ── Audio thread ──────────────────────────────────────────────────────────

  // Take the newest chain; before process(), once a block. Returns whether it
  // works on the bus: those run after all that are added to it, to hear them.
  bool begin();
  // What begin() said.
  bool isInserted() const;
  // Play one block into `bus`, `channels` interleaved. `scratch` is as long as
  // the bus and holds nothing afterwards that anybody needs.
  // `transport` is where the music is at the first of them.
  void process(float *bus, float *scratch, int channels, int frames,
               int sampleRate, const PhAudioTransport &transport = {});
};
