#include "core/PhLineEditor.hpp"

#include "core/PhCodePoints.hpp"

#include <algorithm>

namespace {

// Is seen as one with what is before it: an accent, the voicing of a kana, the
// variant of a kanji, the skin of an emoji.
bool joinsBefore(char32_t point) {
  return (point >= 0x0300 && point <= 0x036F) || point == 0x3099 ||
         point == 0x309A || (point >= 0xFE00 && point <= 0xFE0F) ||
         point == 0x200D || point == 0x20E3 ||
         (point >= 0x1F3FB && point <= 0x1F3FF) ||
         (point >= 0xE0100 && point <= 0xE01EF);
}

bool isStop(const std::u32string &text, size_t place) {
  if (place == 0 || place >= text.size())
    return true;
  // The joiner takes the one after it along: a family is one emoji.
  return !joinsBefore(text[place]) && text[place - 1] != 0x200D;
}

// Of one line, and to be seen.
std::u32string lineOf(std::string_view text) {
  std::u32string points = phCodePoints(text);
  std::erase(points, U'\r');
  std::ranges::replace_if(
      points, [](char32_t p) { return p == U'\n' || p == U'\t'; }, U' ');
  std::erase_if(points, [](char32_t p) { return p < 0x20 || p == 0x7F; });
  return points;
}

} // namespace

std::string PhLineEditor::text() const { return phFromCodePoints(_text); }

void PhLineEditor::setText(std::string_view text) {
  _text = lineOf(text);
  _composition.clear();
  _caret = _anchor = _text.size();
}

void PhLineEditor::insert(std::string_view text) {
  _composition.clear();
  eraseSelected();
  const std::u32string points = lineOf(text);
  _text.insert(_caret, points);
  _caret = _anchor = _caret + points.size();
}

void PhLineEditor::compose(std::string_view text, int cursor) {
  const std::u32string points = lineOf(text);
  // What is selected goes as the first of it is typed.
  if (!points.empty())
    eraseSelected();
  _composition = points;
  _compositionCursor =
      cursor < 0 ? points.size()
                 : std::min(static_cast<size_t>(cursor), points.size());
}

size_t PhLineEditor::place(Move to) const {
  size_t at = _caret;
  const size_t end = _text.size();
  switch (to) {
  case Move::Left:
    if (at > 0)
      --at;
    while (!isStop(_text, at))
      --at;
    break;
  case Move::Right:
    if (at < end)
      ++at;
    while (!isStop(_text, at))
      ++at;
    break;
  case Move::WordLeft:
    while (at > 0 && phIsSpace(_text[at - 1]))
      --at;
    while (at > 0 && !phIsSpace(_text[at - 1]))
      --at;
    break;
  case Move::WordRight:
    while (at < end && !phIsSpace(_text[at]))
      ++at;
    while (at < end && phIsSpace(_text[at]))
      ++at;
    break;
  case Move::Start:
    return 0;
  case Move::End:
    return end;
  }
  return at;
}

void PhLineEditor::move(Move to, bool select) {
  // Out of a selection one goes to its end on that side.
  if (!select && _caret != _anchor && (to == Move::Left || to == Move::Right)) {
    _caret = _anchor = to == Move::Left ? std::min(_caret, _anchor)
                                        : std::max(_caret, _anchor);
    return;
  }
  moveTo(place(to), select);
}

void PhLineEditor::moveTo(size_t place, bool select) {
  _caret = std::min(place, _text.size());
  while (!isStop(_text, _caret))
    --_caret;
  if (!select)
    _anchor = _caret;
}

void PhLineEditor::selectAll() {
  _anchor = 0;
  _caret = _text.size();
}

std::string PhLineEditor::selected() const {
  const size_t from = std::min(_caret, _anchor);
  return phFromCodePoints(std::u32string_view(_text).substr(
      from, std::max(_caret, _anchor) - from));
}

void PhLineEditor::eraseSelected() {
  const size_t from = std::min(_caret, _anchor);
  _text.erase(from, std::max(_caret, _anchor) - from);
  _caret = _anchor = from;
}

void PhLineEditor::erase(Move to) {
  if (_caret == _anchor)
    _anchor = place(to);
  eraseSelected();
}

std::string PhLineEditor::shown() const {
  std::u32string all = _text;
  all.insert(_caret, _composition);
  return phFromCodePoints(all);
}

size_t PhLineEditor::shownCaret() const {
  return _caret + (isComposing() ? _compositionCursor : 0);
}

PhLineEditor::Span PhLineEditor::shownSelection() const {
  return {std::min(_caret, _anchor), std::max(_caret, _anchor)};
}

PhLineEditor::Span PhLineEditor::shownComposition() const {
  return {_caret, _caret + _composition.size()};
}
