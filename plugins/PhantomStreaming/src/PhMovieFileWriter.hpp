#pragma once

#include <os/PhFile.hpp>

#include <condition_variable>
#include <cstdint>
#include <deque>
#include <filesystem>
#include <mutex>
#include <optional>
#include <string>
#include <thread>
#include <vector>

// A file appended to on a thread of its own, so that a disk that stalls for a
// moment does not hold up whoever makes the bytes. Each piece is handed to the
// system as soon as it is written: a program that crashes loses only what was
// still queued.
//
// It gives up -- error() says why, and write() answers false from then on --
// when the disk is nearly full, cannot be written, or falls too far behind.
class PhMovieFileWriter {
public:
  struct Limits {
    size_t queuedBytes = 64u << 20;        // waiting for the disk
    uint64_t reservedBytes = 256ull << 20; // left free on it
    // Whether write() waits for a disk that falls behind, for a show that
    // does not run in real time, rather than give up.
    bool waits = false;
  };

  PhMovieFileWriter() : PhMovieFileWriter(Limits{}) {}
  explicit PhMovieFileWriter(Limits limits);
  ~PhMovieFileWriter();

  PhMovieFileWriter(const PhMovieFileWriter &) = delete;
  PhMovieFileWriter &operator=(const PhMovieFileWriter &) = delete;

  // Makes the file. What was at `path` is overwritten.
  bool open(const std::filesystem::path &path, std::string &error);
  bool write(std::vector<uint8_t> bytes);
  // Writes over what is at `offset`, once everything queued before is written.
  bool overwrite(uint64_t offset, std::vector<uint8_t> bytes);
  // Waits until everything queued is written. False when it was not.
  bool close();

  uint64_t written() const;
  std::string error() const;

private:
  struct Piece {
    std::vector<uint8_t> bytes;
    std::optional<uint64_t> offset; // none: at the end
  };

  bool enqueue(Piece piece);
  void run();
  void fail(std::string why); // under _mutex

  const Limits _limits;
  std::filesystem::path _path;
  PhFile _file; // the thread's, from open to close
  std::thread _thread;

  mutable std::mutex _mutex;
  std::condition_variable _wake;
  std::condition_variable _room;
  std::deque<Piece> _queue;
  size_t _queued = 0;
  uint64_t _written = 0;
  bool _closing = false;
  std::string _error;
};
