#pragma once

#include "PhPcapFrame.hpp"

#include <cstdint>
#include <string>
#include <vector>

struct PhPcapApi;

struct PhPcapDevice {
  std::string name;  // what to open: "eth0", "\Device\NPF_{...}"
  std::string label; // what to show a person
  bool loopback = false;
};

// The network interfaces there are to capture on. This asks every adapter's
// driver, so how long it takes is theirs to decide (17 ms on one Windows
// machine with eight of them): not for a thread that has to keep time.
std::vector<PhPcapDevice> phPcapDevices(const PhPcapApi &api, std::string &why);

// One interface being captured, or sent on.
//
// Not in libpcap's immediate mode: what a recording is after is every frame
// with its stamp, and the kernel stamps a frame as it arrives whenever it is
// read. So frames are left to collect and are read in batches, a tenth of a
// second late at most, which costs far less at a LiDAR's rates.
class PhPcapCapture {
public:
  struct Settings {
    std::string device;
    std::string filter; // BPF; empty takes everything
    int snapLength = 262144;
    bool promiscuous = false;
    // What the kernel holds while this falls behind: disks stall, and what does
    // not fit here is dropped.
    int bufferBytes = 64 * 1024 * 1024;
  };

  enum class Read {
    Frame,   // `frame` is filled, good until the next call
    Idle,    // nothing for now
    Stopped, // breakLoop() was called
    Failed,  // it will not go on: error() says why
  };

  struct Stats {
    uint64_t received = 0;
    uint64_t droppedByKernel = 0;    // this was too slow to read them
    uint64_t droppedByInterface = 0; // the card or its driver lost them
  };

  explicit PhPcapCapture(const PhPcapApi &api);
  ~PhPcapCapture();

  PhPcapCapture(const PhPcapCapture &) = delete;
  PhPcapCapture &operator=(const PhPcapCapture &) = delete;

  bool open(const Settings &settings, std::string &why);
  void close();

  int linkType() const;
  int snapLength() const;
  // Something it could not do as asked and went on without. Empty if none.
  const std::string &warning() const;

  Read next(PhPcapFrame &frame);
  const std::string &error() const;

  // Whatever next() is blocked in returns, by the read timeout at the latest.
  // From any thread, while open.
  void breakLoop();
  // From here next() returns Idle rather than waiting: for taking what is left.
  void stopWaiting();

  Stats stats();

  // Puts a frame on the wire, as it is: it must already be of linkType(). False
  // with error() saying why when the driver would not.
  bool send(const uint8_t *frame, size_t size);

private:
  const PhPcapApi &_api;
  struct pcap *_handle = nullptr;
  bool _nanoseconds = false;
  int _snapLength = 0;
  std::string _warning;
  std::string _error;
};
