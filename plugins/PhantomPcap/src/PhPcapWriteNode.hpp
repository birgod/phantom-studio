#pragma once

#include <scene/graph/PhGraphNode.hpp>

#include <memory>
#include <string>

class PhPcapRecorder;

// Writes what the graph hands it to a capture file: whatever is on `data` each
// time `write` pulses, as one UDP datagram on the port `channel` names. So the
// file is an ordinary capture: Wireshark reads it, and a Pcap Player plays it
// back to whatever listens on that port, at the pace it was written.
//
// `data` is bytes when it is a string, as UDP Receive and the like give it, and
// the value as text otherwise. Pulses come at the graph's own rate, one per
// step for each pin: for traffic any faster than that, record it at the source
// (a Pcap Recorder on Engine).
//
// Takes nothing to be installed. A scene that stops ends its take.
class PhPcapWriteNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPcapWriteNode();
  ~PhPcapWriteNode() override;

  std::string path() const;
  void setPath(const std::string &path);
  int channel() const;
  void setChannel(int channel);
  bool recordOnStart() const;
  void setRecordOnStart(bool recordOnStart);

  // On starts a take; off finishes it.
  bool recording() const;
  void setRecording(bool recording);

  // The file of the current or last take.
  std::string lastFile() const;
  std::string status() const;

  void process() override;

protected:
  void onUnload() override;
  void onStart() override;
  void onStop() override;
};
