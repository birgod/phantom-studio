#pragma once

#include <chrono>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

// The Stream Decks plugged into this computer. Behind an interface so a test
// can plug in its own. Safe from any thread; an open deck is used on one.
class PhStreamDeckHid {
public:
  struct Info {
    uint16_t product = 0;
    std::string serial;
    std::string path; // the system's, to open it by

    // As a person chooses it, the same wherever it is plugged in:
    // "Stream Deck XL (CL01K1A00123)".
    std::string name() const;
  };

  class Deck {
  public:
    virtual ~Deck() = default;
    // One report into `out`, or none (0) within `most`. -1: it is gone.
    virtual int read(std::span<uint8_t> out,
                     std::chrono::milliseconds most) = 0;
    // An output and a feature report. False when it did not take it.
    virtual bool write(const std::vector<uint8_t> &report) = 0;
    virtual bool sendFeature(const std::vector<uint8_t> &report) = 0;
  };

  virtual ~PhStreamDeckHid() = default;
  // Those whose model is known, each once.
  virtual std::vector<Info> list() = 0;
  // Null, with why, when it cannot be opened.
  virtual std::unique_ptr<Deck> open(const Info &info, std::string &why) = 0;

  static std::shared_ptr<PhStreamDeckHid> ofSystem();
};
