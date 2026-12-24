#pragma once

#include "core/PhDiagnostic.hpp"
#include "media/PhVideoReading.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// How pictures are to be read, as a person sets it on the asset they come from
// (a movie, a live input): the colour space and the levels. The asset has the
// properties; this keeps them, and works out what they come to for whoever
// shows the pictures. Any thread.
class PH_API PhVideoReadingSettings {
public:
  // What the status says when there is no colour space, and what follows the
  // reason when there is one that cannot be used.
  struct Words {
    std::string none;
    std::string refused;
  };
  explicit PhVideoReadingSettings(Words words);
  ~PhVideoReadingSettings();

  PhVideoReadingSettings(const PhVideoReadingSettings &) = delete;
  PhVideoReadingSettings &operator=(const PhVideoReadingSettings &) = delete;

  // True when it changed. A colour space is followed from the next read() on,
  // levels at once.
  bool setColorSpace(const std::string &name);
  std::string colorSpace() const;
  bool setLevels(PhVideoLevels to);
  PhVideoLevels levels() const;

  // Works the colour space out, if it or who manages colour is another than
  // the last time. True when status() is another.
  bool read();
  PhDiagnostic status() const;

  // What it comes to.
  const std::shared_ptr<PhVideoReading> &reading() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
