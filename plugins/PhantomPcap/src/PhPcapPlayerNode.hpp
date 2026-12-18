#pragma once

#include <core/PhTransportProvider.hpp>
#include <graph/PhGraphNode.hpp>

#include <cstdint>
#include <memory>
#include <string>

class PhPcapDeviceList;
class PhPcapFrameSink;

// Where a Pcap Player's traffic goes. Stored by name, so new values are
// appended.
enum class PhPcapOutput : uint8_t {
  Socket,    // the datagrams, from an ordinary socket: no driver, no privileges
  Interface, // the frames, onto a network interface: takes Npcap on Windows
  Graph,     // nowhere: the payloads come out of the node's data pin only
};

// Plays a packet capture back: at the pace it was recorded, its UDP datagrams
// go out from an ordinary socket to the ports they were recorded going to,
// where a UDP Receive node, an OSC node or a device listening hears the take
// again.
//
// Or, as its output says, onto a network interface as frames, for equipment on
// the other end of a cable. That has to be armed every time: a project does not
// remember it and a scene stopping undoes it, so nothing reaches a network
// because a project was opened. Unarmed it goes through the motions, and the
// status says what would have gone.
//
// Whatever the output, the payloads also come out of the `data` pin, joined for
// each step, with `played` pulsing: a serial or a TCP take goes back through a
// Serial Write or a TCP Client. Graph sends nothing anywhere else.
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
  PhPcapOutput output() const;
  void setOutput(PhPcapOutput output);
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

  // On an interface.
  std::string device() const;
  void setDevice(const std::string &device);
  // The interfaces, "name\tlabel" per line (PhMeta::OptionsMethod). Answers at
  // once.
  std::string deviceOptions() const;
  bool armed() const;
  void setArmed(bool armed);
  std::string destinationMac() const;
  void setDestinationMac(const std::string &mac);
  std::string sourceMac() const;
  void setSourceMac(const std::string &mac);
  std::string destinationIp() const;
  void setDestinationIp(const std::string &address);
  std::string sourceIp() const;
  void setSourceIp(const std::string &address);

  std::string status() const;

  void process() override;

  PhTransport *transport() override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;

  // For a test, to give them a capturing half of their own.
  PhPcapFrameSink &frameSink();
  PhPcapDeviceList &devices();
};
