#pragma once

#include <core/PhTransport.hpp>
#include "PhPcapSink.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <string>

// Plays a capture: hands its frames to a sink at the pace they were recorded,
// on a thread of its own, so a frame goes when it is due and not when a scene
// next steps.
//
// The clock is the player's: position() runs while playing whether or not there
// is anything to send. Frames that fall behind it go at once rather than being
// dropped, since a receiver that misses a packet misses it for good, and
// status() says how far behind they are.
//
// Every call is safe from any thread and returns at once; opening a file and
// seeking happen on the player's thread, and isCued() says when they have.
class PhPcapPlayer : public PhTransport {
public:
  PhPcapPlayer();
  ~PhPcapPlayer() override;

  // Starts and stops the thread. Commands wait for open(); close() stops
  // playing and lets go of the file.
  void open();
  void close();

  // A capture file; project:// and the other roots work. Changing it stops
  // playing and goes back to the start.
  std::string path() const;
  void setPath(const std::string &path);

  // A BPF expression choosing which frames reach the sink. The rest still pass
  // in time, so a filter changes what is heard and not when. One that does not
  // compile lets nothing through, and status() says why.
  std::string filter() const;
  void setFilter(const std::string &expression);

  void setSink(std::shared_ptr<PhPcapSink> sink);

  // What it is doing, or why it cannot.
  std::string status() const;
  // Frames handed to the sink since the file was opened.
  uint64_t delivered() const;

  // Testing: a mix clock other than the audio server's.
  void setMixClock(std::function<double()> clock);

  // Every player's thread stops: the plugin's code is about to go.
  static void stopAll();

  // PhTransport
  void play() override;
  void pause() override;
  void stop() override;
  void seek(double seconds) override;
  PhPlaybackState playbackState() const override;
  double position() const override;
  // 0 until the file has been read through.
  double duration() const override;
  void setLoop(bool loop) override;
  bool loop() const override;
  // 0.01 to 100; 1 is as recorded.
  void setRate(double rate) override;
  double rate() const override;
  // Nothing reaches the sink, and the clock keeps going.
  void setMute(bool mute) override;
  bool mute() const override;
  // Packets have no loudness: kept, because the transport carries it.
  void setVolume(float volume) override;
  float volume() const override;
  bool isCued() const override;
  void playAt(double mixTime, double position) override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
