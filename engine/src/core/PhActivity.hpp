#pragma once

#include "reflection/PhApi.hpp"

#include <cstdint>
#include <string>
#include <vector>

// Something under way in the background that a person may be waiting for: a
// scene opening, a shader compiling, an export. It is there for as long as the
// object is, and whoever shows what goes on (the editor's status bar) asks for
// all there are.
//
//   PhActivity activity("Exporting the project");
//
// Any thread, and nothing has to be running for it.
class PH_API PhActivity {
public:
  struct Info {
    uint64_t id = 0;
    std::string title;
    double part = -1.0;  // done of it, 0 to 1; less than 0: not known
    int64_t beganNs = 0; // PhHostClock
  };

  // `title` says what is done and to what, to be read by a person.
  explicit PhActivity(std::string title);
  ~PhActivity();
  PhActivity(const PhActivity &) = delete;
  PhActivity &operator=(const PhActivity &) = delete;

  void setPart(double part);

  // All there are, the one that began first in front.
  static std::vector<Info> current();

private:
  uint64_t _id = 0;
};
