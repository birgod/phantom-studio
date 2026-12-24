#pragma once

#include "core/PhImage.hpp"

#include <cstdint>
#include <memory>
#include <mutex>
#include <utility>

// Which of its codes a movie's picture uses. Files are often wrong about it: a
// camera's log is often put on all of them, in a ProRes that says video range.
enum class PhVideoLevels : uint8_t {
  FromFile,
  Video, // black on 16 and white on 235 of 255 (64 and 940 of 1023)
  Full,  // all of them
};

// How the pictures of a movie are to be read where a person overrules the file:
// what PhMovieResource was told, shared with everyone playing it, so that a
// change shows in what is playing. Any thread.
class PhMovieReading {
public:
  struct Choice {
    // What the signal stands for; null for what the file says.
    std::shared_ptr<const PhLightCurve> light;
    PhVideoLevels levels = PhVideoLevels::FromFile;

    bool operator==(const Choice &) const = default;

    PhYuvEncoding encoding(PhYuvEncoding file) const {
      if (levels != PhVideoLevels::FromFile)
        file.fullRange = levels == PhVideoLevels::Full;
      return file;
    }
  };

  void set(Choice choice) {
    const std::lock_guard lock(_mutex);
    if (_choice == choice)
      return;
    _choice = std::move(choice);
    ++_revision;
  }
  // `revision` is another number after every change.
  Choice get(uint64_t *revision = nullptr) const {
    const std::lock_guard lock(_mutex);
    if (revision)
      *revision = _revision;
    return _choice;
  }

private:
  mutable std::mutex _mutex;
  Choice _choice;
  uint64_t _revision = 0;
};
