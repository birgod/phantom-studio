#pragma once

#include <graph/PhGraphNode.hpp>

#include <cstdint>
#include <memory>
#include <string>

class PhPcapRecorder;

// What a Pcap Recorder records. Stored by name, so new values are appended.
enum class PhPcapRecordSource : uint8_t {
  Interface, // what crosses a network interface: takes Npcap on Windows
  Engine,    // the UDP this program receives on the ports named: takes nothing
};

// Records network traffic to a capture file: pulse `record`, then `stop`, or
// turn `recording` on and off. A Pcap Player plays the file back, and so does
// anything else that reads captures.
//
// A scene that stops ends its take. Recording from an interface on Windows
// takes Npcap, which is installed separately; without it the status says so.
class PhPcapRecorderNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPcapRecorderNode();
  ~PhPcapRecorderNode() override;

  std::string path() const;
  void setPath(const std::string &path);
  PhPcapRecordSource source() const;
  void setSource(PhPcapRecordSource source);
  // For Engine: "9000, 6454".
  std::string udpPorts() const;
  void setUdpPorts(const std::string &ports);
  std::string device() const;
  void setDevice(const std::string &device);
  // The interfaces, "name\tlabel" per line (PhMeta::OptionsMethod). Answers at
  // once.
  std::string deviceOptions() const;
  std::string filter() const;
  void setFilter(const std::string &filter);
  int snapLength() const;
  void setSnapLength(int bytes);
  bool promiscuous() const;
  void setPromiscuous(bool promiscuous);
  int bufferMegabytes() const;
  void setBufferMegabytes(int megabytes);
  bool recordOnStart() const;
  void setRecordOnStart(bool recordOnStart);

  // On starts a take; off finishes it. Settings changed meanwhile are for the
  // next one.
  bool recording() const;
  void setRecording(bool recording);

  // The file of the current or last take.
  std::string lastFile() const;
  std::string status() const;

  void process() override;

protected:
  void onLoad() override;
  void onUnload() override;
  void onStart() override;
  void onStop() override;

  // For a test, to give it a capturing half of its own.
  PhPcapRecorder &recorder();
};
