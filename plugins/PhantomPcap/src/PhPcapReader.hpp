#pragma once

#include "PhPcapFrame.hpp"

#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

// Reads a capture, pcap or pcapng, in order, with every stamp in nanoseconds
// whatever the file's own resolution.
//
// A classic pcap can be jumped around in by file position, each record standing
// alone. A pcapng cannot: what its packets mean depends on the blocks before
// them, a new section forgets those, and nothing outside libpcap can see where
// its sections are. So it only starts over.
class PhPcapReader {
public:
  PhPcapReader();
  ~PhPcapReader();

  PhPcapReader(const PhPcapReader &) = delete;
  PhPcapReader &operator=(const PhPcapReader &) = delete;

  bool open(const std::filesystem::path &path, std::string &why);
  void close();
  bool isOpen() const;
  int linkType() const;

  // The next frame, good until the next call here. False at the end of the file
  // -- or where it stops making sense, a recording cut off by a crash usually:
  // everything before that is still good, and damage() says so.
  bool next(PhPcapFrame &frame);
  const std::string &damage() const;

  bool canSeek() const;
  // Where the next frame starts, for seek(). -1 when !canSeek().
  int64_t tell() const;
  bool seek(int64_t position);

  // Back to the first frame, either format.
  bool rewind(std::string &why);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

// A BPF expression, as tcpdump and Wireshark's capture filters write them,
// applied to frames that are already in hand. "udp port 2368" only knows a
// fragmented datagram by its first fragment: the rest carry no port.
class PhPcapFilter {
public:
  PhPcapFilter();
  ~PhPcapFilter();

  PhPcapFilter(const PhPcapFilter &) = delete;
  PhPcapFilter &operator=(const PhPcapFilter &) = delete;

  // An empty expression lets everything through.
  bool compile(const std::string &expression, int linkType, std::string &why);
  void clear();

  bool matches(const PhPcapFrame &frame) const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
