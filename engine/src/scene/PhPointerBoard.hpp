#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <mutex>
#include <set>
#include <string>
#include <vector>

// Where a pointer is in a scene, as the scene found it: said after each thing
// the pointer did.
struct PhPointerReport {
  int pointer = 0;
  // The node under it and those above that one, innermost first; none when it
  // is over nothing.
  std::vector<std::string> over;
  // The same of the node it has pressed, until it is let go.
  std::vector<std::string> held;
  // On what is under it. A 2D scene's are at z = 0 and face +Z.
  PhVector3f position{0.0f, 0.0f, 0.0f};
  PhVector3f normal{0.0f, 0.0f, 1.0f};
  PhVector2f uv{0.0f, 0.0f};
  int copy = -1;
  // Where the point pressed has been carried to, and where it was pressed.
  PhVector3f grabbed{0.0f, 0.0f, 0.0f};
  PhVector3f pressedAt{0.0f, 0.0f, 0.0f};
  // How far a wheel turned with this, in notches.
  float scroll = 0.0f;
};

// The pointers on one node and what is under it, for whoever is on another
// thread: the graph of another scene, which looks once a step and has to hear
// of a tap that began and ended between two looks.
class PH_API PhPointerWatch {
public:
  struct Reading {
    bool over = false;
    bool held = false;
    PhVector3f position{0.0f, 0.0f, 0.0f};
    PhVector3f normal{0.0f, 0.0f, 1.0f};
    PhVector2f uv{0.0f, 0.0f};
    int copy = -1;
    // How far the point pressed has been carried since it was.
    PhVector3f drag{0.0f, 0.0f, 0.0f};
    // The node itself that was hit: the one watched or one under it.
    std::string part;
    // Each only ever rises, the wheel's either way.
    uint64_t entries = 0;
    uint64_t exits = 0;
    uint64_t presses = 0;
    uint64_t releases = 0;
    double scrolled = 0.0;
  };
  Reading reading() const;

  void hear(const std::string &node, const PhPointerReport &report);

private:
  mutable std::mutex _mutex;
  Reading _reading;
  std::set<int> _over;
  std::set<int> _holding;
};

// The nodes somebody watches the pointers on, by their ids. A scene says where
// its pointers are, and those watched hear it.
class PH_API PhPointerBoard {
public:
  // One per node, shared, for as long as anybody holds on to it.
  static std::shared_ptr<const PhPointerWatch> watch(const std::string &node);
  // Whether any node is: what is reported is not put together for nobody.
  static bool isWatched();
  static void report(const PhPointerReport &report);
};
