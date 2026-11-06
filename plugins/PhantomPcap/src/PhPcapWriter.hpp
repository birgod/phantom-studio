#pragma once

#include <cstddef>
#include <cstdint>
#include <filesystem>
#include <memory>
#include <string>

// Writes frames to a classic pcap with nanosecond stamps, which every tool that
// reads captures reads. libpcap writes no other format.
//
// write() copies the frame and returns: the disk is another thread's to wait
// for, since whoever calls this is usually receiving and must not stop to. A
// frame that finds the queue full is dropped and counted rather than making its
// sender wait. Any number of threads may write.
class PhPcapWriter {
public:
  // The longest frame libpcap will read back. Its writer takes anything, but a
  // file holding a longer one fails at that frame when it is opened again, so
  // frames are cut to this.
  static constexpr int kMaxSnapLength = 262144;
  static constexpr size_t kDefaultQueueBytes = 64 * 1024 * 1024;

  PhPcapWriter();
  ~PhPcapWriter();

  PhPcapWriter(const PhPcapWriter &) = delete;
  PhPcapWriter &operator=(const PhPcapWriter &) = delete;

  // Starts `path` over, making its directories. The file holds one link type.
  bool open(const std::filesystem::path &path, int linkType, std::string &why,
            int snapLength = kMaxSnapLength,
            size_t queueBytes = kDefaultQueueBytes);
  // What is queued is written first. Safe when not open.
  void close();
  bool isOpen() const;

  // False when the frame was dropped: the queue is full, the file is not open
  // or writing it has failed.
  bool write(int64_t timeNs, const void *frame, size_t captured,
             size_t wireLength);
  // A frame in two pieces, as one in the file: a header made here and a payload
  // that is someone else's, with no copy to put them together first.
  bool writeParts(int64_t timeNs, const void *head, size_t headSize,
                  const void *body, size_t bodySize, size_t wireLength);

  uint64_t packets() const; // written to the file
  uint64_t bytes() const;   // of frames, written to the file
  uint64_t dropped() const; // never queued
  // Why writing stopped (a full disk, usually). Empty while all is well.
  std::string error() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
