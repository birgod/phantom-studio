#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>
#include <functional>
#include <memory>
#include <string>

// What is shown one piece after another and takes its time to read: the frames
// of a file. Read on threads, ahead of what is asked for, and kept for as long
// as there is room, so that a loop is read once.
//
// Those that are shown together -- each mesh of a file -- share a Pool: its
// threads, which read what is wanted the soonest of all of them, and its room.
class PH_API PhReadAhead {
public:
  using Item = std::shared_ptr<const void>;
  struct Read {
    Item item; // null when it could not be read
    size_t bytes = 0;
    std::string error;
  };
  // On a thread of the pool, several at once. What it throws is an error.
  using Reader = std::function<Read(size_t index)>;

  class PH_API Pool {
  public:
    // `room` is in bytes, of all that is kept.
    Pool(size_t room, unsigned threads);
    ~Pool();
    Pool(const Pool &) = delete;
    Pool &operator=(const Pool &) = delete;

    void setRoom(size_t bytes);
    size_t heldBytes() const;

  private:
    friend class PhReadAhead;
    struct Impl;
    std::unique_ptr<Impl> _impl;
  };

  explicit PhReadAhead(std::shared_ptr<Pool> pool);
  // Waits for what is being read.
  ~PhReadAhead();
  PhReadAhead(const PhReadAhead &) = delete;
  PhReadAhead &operator=(const PhReadAhead &) = delete;

  // Of `count` pieces. Begins with nothing read.
  void setSource(size_t count, Reader reader);
  size_t count() const;

  // Null while it is on its way, and for good when it cannot be read
  // (isBroken). Those after it are read next: before it with `isBackwards`, and
  // past the end the beginning with `goesRound`.
  Item get(size_t index, bool isBackwards = false, bool goesRound = false);
  // As above, without asking for anything.
  Item find(size_t index) const;
  bool isBroken(size_t index) const;
  // Of the first one that could not be read, and why it could not.
  size_t brokenIndex() const;
  std::string error() const;
  size_t heldBytes() const;
  // Lets go of all of it. The next get() begins again.
  void release();

private:
  struct Impl;
  std::shared_ptr<Pool> _pool;
  std::shared_ptr<Impl> _impl;
};
