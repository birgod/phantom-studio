#pragma once

#include "reflection/PhApi.hpp"

#include <cstddef>
#include <string>
#include <string_view>

/**
 * @brief One line of text as it is typed
 *
 * A caret, what is selected, and what an input method (Japanese, Chinese,
 * Korean) is still making of the keys, which is shown at the caret and is no
 * part of the text until it is settled. Places are counted in code points; the
 * caret never stops inside of what is seen as one character.
 */
class PH_API PhLineEditor {
public:
  std::string text() const;
  // From elsewhere: the caret goes to its end.
  void setText(std::string_view text);

  // In place of what is selected. A line break is a space, and what is not to
  // be seen is left out.
  void insert(std::string_view text);
  // What the input method shows now, empty once it is done; `cursor` is where
  // in it, in code points, less than 0 for its end.
  void compose(std::string_view text, int cursor = -1);
  bool isComposing() const { return !_composition.empty(); }

  enum class Move { Left, Right, WordLeft, WordRight, Start, End };
  // With `select`, what is passed over is selected.
  void move(Move to, bool select = false);
  void moveTo(size_t place, bool select = false);
  void selectAll();
  std::string selected() const;
  // What is selected; with nothing selected, what is between the caret and
  // where the move would take it.
  void erase(Move to);

  // ── As it is drawn: with what is composed in its place ───────────────────
  std::string shown() const;
  size_t shownLength() const { return _text.size() + _composition.size(); }
  size_t shownCaret() const;
  struct Span {
    size_t from = 0;
    size_t to = 0;
    bool empty() const { return from == to; }
  };
  // Nothing is selected while something is composed.
  Span shownSelection() const;
  Span shownComposition() const;

private:
  size_t place(Move to) const;
  void eraseSelected();

  std::u32string _text;
  std::u32string _composition;
  size_t _compositionCursor = 0;
  size_t _caret = 0;
  size_t _anchor = 0; // the other end of what is selected
};
