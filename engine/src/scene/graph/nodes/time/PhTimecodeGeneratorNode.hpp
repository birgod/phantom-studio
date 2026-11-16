#pragma once

#include "core/PhRef.hpp"
#include "core/PhTimecode.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

class PhSensorSourceResource;

// Where a Timecode Generator's code comes from.
enum class PhTimecodeGeneratorSource {
  Internal,  // its own clock: play / stop / locate
  TimeOfDay, // this computer's clock, local time
  Transport, // a player's position: a timeline, a media player
  Timecode,  // a timecode device's (regenerating, or converting the rate)
};

// Sends a timecode: as LTC on an audio bus (route the bus to the output the
// other machines' LTC inputs are wired to), as Art-Net, or both.
//
// The LTC is made in the mix, so each frame begins on the sample it should;
// this node only says where it is (PhLtcSource::follow) when what it follows
// moves otherwise than the code would have counted on its own -- a locate, a
// change of speed, drift past half a frame. That same count is the clock the
// Art-Net packets are sent by, one as each frame begins (to within the graph's
// step).
//
// Stopped, it sends nothing, as a stopped tape machine does.
class PH_API PhTimecodeGeneratorNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTimecodeGeneratorNode();
  ~PhTimecodeGeneratorNode() override;

  // LTC, on `bus` at `level`.
  bool sendLtc() const;
  void setSendLtc(bool send);
  const std::string &bus() const;
  void setBus(const std::string &bus);
  // Peak level in dBFS.
  float level() const;
  void setLevel(float dbfs);
  PhTimecodeRate rate() const;
  void setRate(PhTimecodeRate rate);
  PhTimecodeGeneratorSource source() const;
  void setSource(PhTimecodeGeneratorSource source);

  // Art-Net OpTimeCode to `artNetHost` (a broadcast address, usually) on
  // port 6454, as stream `artNetStream`.
  bool sendArtNet() const;
  void setSendArtNet(bool send);
  const std::string &artNetHost() const;
  void setArtNetHost(const std::string &host);
  int artNetStream() const;
  void setArtNetStream(int stream);

  // Internal: where it is when the graph starts, and whether it runs then.
  const std::string &start() const;
  void setStart(const std::string &start);
  bool playOnStart() const;
  void setPlayOnStart(bool play);

  // Transport: the object whose player it follows, and the timecode its
  // position 0 is.
  const std::string &target() const;
  void setTarget(const std::string &id);
  const std::string &offset() const;
  void setOffset(const std::string &offset);

  // Timecode: the device whose Timecode sensor it follows.
  PhRef<PhSensorSourceResource> device() const;
  void setDevice(PhRef<PhSensorSourceResource> device);

  void process() override;
  bool needsGraphTick() const override { return true; }

protected:
  void onStart() override;
  void onStop() override;
  void onUnload() override;
};
