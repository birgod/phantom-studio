#pragma once

#include "audio/PhAudioSpectrum.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <vector>

class PhAudioTap;

// What a bus of the mix sounds like, for what shows it or goes by it. One
// thread's, as the tap it reads from is.
class PH_API PhBusEar {
public:
  // What the mix that reaches the speakers is called here, where no name at all
  // is no bus.
  static constexpr const char *Master = "Master";
  // As the audio server knows it.
  static std::string nameOf(const std::string &bus);
  // Those there are, a line each.
  static std::string options();
  static bool isThere(const std::string &bus);

  PhBusEar();
  ~PhBusEar();
  PhBusEar(const PhBusEar &) = delete;
  PhBusEar &operator=(const PhBusEar &) = delete;

  int sampleRate() const;
  // Another whenever what comes next has nothing to do with what came before.
  uint64_t turn() const { return _turn; }

  // Puts what has come since it was last asked after `sound`, `channels` to a
  // frame. False when there was nothing, and `channels` stays as it is.
  bool listen(const std::string &bus, std::vector<float> &sound, int &channels);

private:
  void let();

  std::unique_ptr<PhAudioTap> _tap;
  std::string _bus;
  uint64_t _layout = 0;
  uint64_t _turn = 0;
  std::vector<float> _read;
};

// How loud a bus is in each of its bands, moment by moment: up at once, and
// down no faster than it is told to.
class PH_API PhBusSpectrum {
public:
  static constexpr int MostBands = 256;
  struct Look {
    std::string bus;
    int bands = 60;
    double lowest = 20.0, highest = 20000.0; // hertz
    double quietest = -90.0; // dB; nobody asks how far below it is
    double falls = 26.0;     // dB a second
  };

  PhBusSpectrum();

  // Whether the levels are others now.
  bool listen(const Look &look);
  // In decibels, the lowest band's first: where a sine as loud as all of the
  // band would be.
  const std::vector<double> &levels() const { return _levels; }

private:
  PhBusEar _ear;
  uint64_t _turn = 0;
  int _channels = 1;
  std::vector<float> _sound;
  double _quiet = 0.0;  // for how long nothing has come
  double _fallen = 0.0; // for how long the levels have been as they are
  PhAudioSpectrum _spectrum;
  std::vector<double> _levels;
  int64_t _last;
};

// The wave of a bus, all its channels as one, standing still from one crossing
// of nothing to the next.
class PH_API PhBusWave {
public:
  PhBusWave();

  // Keeps what it takes to show the last `seconds`, 1 at most. Whether anything
  // came, or it is another sound altogether.
  bool listen(const std::string &bus, double seconds);
  // Of so many seconds, from its last crossing upwards that has all of them
  // after it. Empty until there is twice as much to look for one in.
  std::span<const float> shown(double seconds) const;
  // For how long nothing has come, in seconds.
  double quiet() const { return _quiet; }

private:
  size_t frames(double seconds) const;

  PhBusEar _ear;
  uint64_t _turn = 0;
  std::vector<float> _wave;
  double _quiet = 0.0;
  int64_t _last;
};
