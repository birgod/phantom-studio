#pragma once

#include "math/PhRect.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <mutex>
#include <string>
#include <utility>

// One thing typed at a window while its text is taken
// (PhInputServer::startText), in the order it was typed. The keyboard's layout
// and the input method have had their say: this is what they made of the keys.
struct PH_API PhTextInput {
  enum class Kind : uint8_t {
    Insert,  // `text`, settled -- or pasted
    Compose, // `text` is what the input method shows; empty: no longer
    Left,
    Right,
    Start,
    End,
    Erase, // before the caret
    EraseForward,
    SelectAll,
    Copy,
    Cut,
    Accept, // Enter
    Cancel, // Escape
    // In a text of one line these two go to its ends.
    Up,
    Down,
    Next, // Tab; back, with `select`
  };
  Kind kind = Kind::Insert;
  std::string text;
  int cursor = -1;     // in what is composed, in code points; less than 0: end
  bool select = false; // Shift
  bool word = false;   // a word at a time
};

// Between a text field, on its scene's thread, and who hands it what is typed,
// on the main one: from the press that gave the field the keyboard until
// either has had enough. The field keeps hold of it for as long.
class PH_API PhTextSession {
public:
  struct Told {
    // Where the caret is, 0..1 across the layer from its top-left: the input
    // method shows its choices there.
    PhRectf caret{0.0f, 0.0f, 0.0f, 1.0f};
    bool ended = false;
  };
  Told told() const {
    const std::lock_guard lock(_mutex);
    return _told;
  }
  void tell(const PhRectf &caret) {
    const std::lock_guard lock(_mutex);
    _told.caret = caret;
  }
  // Copied out of it, for the clipboard, which is the main thread's; and that,
  // once: empty when there is nothing new.
  void copy(std::string text) {
    const std::lock_guard lock(_mutex);
    _copied = std::move(text);
  }
  std::string takeCopied() {
    const std::lock_guard lock(_mutex);
    return std::exchange(_copied, {});
  }
  void end() {
    const std::lock_guard lock(_mutex);
    _told.ended = true;
  }

private:
  mutable std::mutex _mutex;
  Told _told;
  std::string _copied;
};
