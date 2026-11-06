#pragma once

#include <PhGraphNode.hpp>
#include <PhTransportProvider.hpp>
#include <memory>
#include <string>

// Plays a packet capture back onto the network: its UDP datagrams go out from
// an ordinary socket at the pace they were recorded, to the ports they were
// recorded going to. A UDP Receive node, an OSC node or a device listening on
// those ports hears the take again.
//
// A transport like any player's: the pins drive it, and a timeline can conduct
// it alongside video and sound.
class PhPcapPlayerNode : public PhGraphNode, public PhTransportProvider {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPcapPlayerNode();
  ~PhPcapPlayerNode() override;

  std::string path() const;
  void setPath(const std::string &path);
  std::string target() const;
  void setTarget(const std::string &target);
  std::string portMap() const;
  void setPortMap(const std::string &map);
  std::string filter() const;
  void setFilter(const std::string &filter);
  bool loop() const;
  void setLoop(bool loop);
  double rate() const;
  void setRate(double rate);
  bool playOnStart() const;
  void setPlayOnStart(bool playOnStart);

  std::string status() const;

  void process() override;

  PhTransport *transport() override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;
};
