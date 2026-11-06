#pragma once

#include <PhGraphNode.hpp>
#include <memory>
#include <string>

class PhPcapRecorder;

// Records what crosses a network interface to a capture file: pulse `record`,
// then `stop`, or turn `recording` on and off. A Pcap Player plays the file
// back, and so does anything else that reads captures.
//
// A scene that stops ends its take. On Windows this takes Npcap, which is
// installed separately; without it the status says so.
class PhPcapRecorderNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhPcapRecorderNode();
  ~PhPcapRecorderNode() override;

  std::string path() const;
  void setPath(const std::string &path);
  std::string device() const;
  void setDevice(const std::string &device);
  // The interfaces, "name\tlabel" per line (options_method). Answers at once.
  std::string deviceChoices() const;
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
