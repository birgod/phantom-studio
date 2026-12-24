#include "PhBrowserHand.hpp"

#include <serialization/PhArchive.hpp>
#include "PhBrowserPage.hpp"

#include <cmath>
#include <utility>

namespace {

// A finger has a number of its own in the upper bits (PhPointerRouter).
bool isFinger(int pointer) { return pointer >> 20 != 0; }

} // namespace

void PhBrowserHand::take(PhBrowserPage &page, const Pointer &pointer) {
  const auto send = [&](const char *what, const char *phase, auto &&...more) {
    PhArchive told = PhArchive::object({{"do", what}, {"phase", phase}});
    told["x"] = static_cast<double>(pointer.at.x());
    told["y"] = static_cast<double>(pointer.at.y());
    (more(told), ...);
    page.input(std::move(told));
  };
  const auto focus = [&] {
    page.input(PhArchive::object({{"do", "focus"}, {"on", true}}));
  };

  if (isFinger(pointer.pointer)) {
    const auto id = [&](PhArchive &told) { told["id"] = pointer.pointer; };
    switch (pointer.phase) {
    case Phase::Press:
      if (pointer.onPicture && _fingers.insert(pointer.pointer).second) {
        focus();
        send("touch", "press", id);
      }
      break;
    case Phase::Move:
      if (_fingers.contains(pointer.pointer))
        send("touch", "move", id);
      break;
    case Phase::Release:
    case Phase::Cancel:
      if (_fingers.erase(pointer.pointer) > 0)
        send("touch", pointer.phase == Phase::Release ? "release" : "cancel",
             id);
      break;
    case Phase::Scroll:
      break;
    }
    return;
  }

  // Another mouse waits until this one is let go.
  if (_held && _mouse != pointer.pointer)
    return;
  const auto held = [&](PhArchive &told) { told["held"] = _held; };
  const auto clicks = [&](PhArchive &told) { told["clicks"] = _clicks; };
  switch (pointer.phase) {
  case Phase::Press: {
    if (_held || !pointer.onPicture)
      return;
    const auto now = std::chrono::steady_clock::now();
    const bool again = _mouse == pointer.pointer &&
                       now - _clickedAt < std::chrono::milliseconds(400) &&
                       std::hypot(pointer.felt.x() - _clicked.x(),
                                  pointer.felt.y() - _clicked.y()) < 6.0f;
    _clicks = again ? _clicks % 3 + 1 : 1;
    _clickedAt = now;
    _clicked = pointer.felt;
    _mouse = pointer.pointer;
    _held = true;
    focus();
    send("pointer", "press", clicks);
    break;
  }
  case Phase::Move:
    _mouse = pointer.pointer;
    if (_held || pointer.onPicture)
      send("pointer", "move", held);
    else
      send("pointer", "leave");
    break;
  case Phase::Scroll:
    if (pointer.onPicture)
      send("pointer", "wheel", [&](PhArchive &told) {
        told["dx"] = static_cast<double>(pointer.scroll.x());
        told["dy"] = static_cast<double>(pointer.scroll.y());
      });
    break;
  case Phase::Release:
  case Phase::Cancel:
    if (std::exchange(_held, false))
      send("pointer", "release", clicks);
    if (pointer.phase == Phase::Cancel)
      send("pointer", "leave");
    break;
  }
}

void PhBrowserHand::letGo(PhBrowserPage *page) {
  if (page) {
    if (_held)
      page->input(PhArchive::object({{"do", "pointer"}, {"phase", "release"}}));
    for (const int finger : _fingers)
      page->input(PhArchive::object(
          {{"do", "touch"}, {"phase", "cancel"}, {"id", finger}}));
  }
  _held = false;
  _fingers.clear();
}
