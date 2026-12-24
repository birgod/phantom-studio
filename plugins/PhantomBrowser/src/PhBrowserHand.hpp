#pragma once

#include <math/PhVector.hpp>
#include <scene/PhPointerRouting.hpp>

#include <chrono>
#include <set>

class PhBrowserPage;

// A mouse and fingers on a page's picture, wherever that is shown: what of
// them the page is told, so that a click, a double click and a drag are what
// they are to a browser.
class PhBrowserHand {
public:
  using Phase = PhScenePointer::Phase;
  struct Pointer {
    Phase phase = Phase::Move;
    int pointer = 0;
    PhVector2f at{0.0f, 0.0f}; // in the picture's pixels
    bool onPicture = false;
    // Where it is for whoever moves it, in pixels: near enough is a double
    // click.
    PhVector2f felt{0.0f, 0.0f};
    PhVector2f scroll{0.0f, 0.0f}; // notches
  };

  void take(PhBrowserPage &page, const Pointer &pointer);
  // Nobody will tell of the releases any more. The page may be gone.
  void letGo(PhBrowserPage *page);

  bool isPressed() const { return _held || !_fingers.empty(); }
  bool holds(int pointer) const {
    return (_held && _mouse == pointer) || _fingers.contains(pointer);
  }
  // Where it was pressed last, as it was felt.
  const PhVector2f &pressedAt() const { return _clicked; }

private:
  // A page has one mouse: the one that presses it, or was there last.
  int _mouse = -1;
  bool _held = false;
  std::set<int> _fingers;
  int _clicks = 0;
  std::chrono::steady_clock::time_point _clickedAt{};
  PhVector2f _clicked{0.0f, 0.0f};
};
