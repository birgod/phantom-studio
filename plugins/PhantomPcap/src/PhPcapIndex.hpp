#pragma once

#include <cstdint>
#include <filesystem>
#include <memory>
#include <optional>

// Where in a capture each moment is, found by reading the file through on a
// thread of its own: a long take runs to tens of gigabytes, and nothing need
// wait for that. Until it has finished the length is unknown and a seek past
// what it has read so far reads forward from there.
//
// Time here never runs backwards: a capture's frames are not always in stamp
// order (one card's queues, two cards), and each counts as the latest stamp so
// far, which is the clock playback goes by too.
class PhPcapIndex {
public:
  struct Entry {
    int64_t timeNs = 0;
    int64_t position = -1; // for PhPcapReader::seek
  };

  PhPcapIndex();
  ~PhPcapIndex();

  PhPcapIndex(const PhPcapIndex &) = delete;
  PhPcapIndex &operator=(const PhPcapIndex &) = delete;

  void start(const std::filesystem::path &path);
  void stop();

  // The last place at or before `timeNs` that can be jumped to. None before the
  // first has been read, and never for a file that cannot be jumped in.
  std::optional<Entry> find(int64_t timeNs) const;

  bool complete() const;
  // From the first frame to the last. 0 until complete().
  int64_t durationNs() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
