#include "scene/composite/components/PhTextEntry.hpp"

#include "input/PhTextInput.hpp"
#include "render/PhPanelPainter.hpp"

#include <algorithm>
#include <cmath>
#include <utility>

void PhTextEntry::begin(std::shared_ptr<PhTextSession> session,
                        const std::string &text) {
  _session = std::move(session);
  _line = {};
  _line.setText(text);
  _pointer = -1;
}

void PhTextEntry::end() {
  if (const auto session = release())
    session->end();
}

std::shared_ptr<PhTextSession> PhTextEntry::release() {
  _pointer = -1;
  return std::exchange(_session, nullptr);
}

PhTextEntry::Did PhTextEntry::type(const PhTextInput &input) {
  if (!_session)
    return Did::Nothing;
  using Kind = PhTextInput::Kind;
  using Move = PhLineEditor::Move;
  if (input.kind == Kind::Insert) {
    _line.insert(input.text);
    return Did::Changed;
  }
  if (input.kind == Kind::Compose) {
    _line.compose(input.text, input.cursor);
    return Did::Changed;
  }
  // The input method's, while it is at it.
  if (_line.isComposing())
    return Did::Nothing;
  switch (input.kind) {
  case Kind::Left:
    _line.move(input.word ? Move::WordLeft : Move::Left, input.select);
    break;
  case Kind::Right:
    _line.move(input.word ? Move::WordRight : Move::Right, input.select);
    break;
  case Kind::Start:
  case Kind::Up:
    _line.move(Move::Start, input.select);
    break;
  case Kind::End:
  case Kind::Down:
    _line.move(Move::End, input.select);
    break;
  case Kind::Erase:
    _line.erase(input.word ? Move::WordLeft : Move::Left);
    break;
  case Kind::EraseForward:
    _line.erase(input.word ? Move::WordRight : Move::Right);
    break;
  case Kind::SelectAll:
    _line.selectAll();
    break;
  case Kind::Copy:
  case Kind::Cut:
    if (std::string selected = _line.selected(); !selected.empty()) {
      _session->copy(std::move(selected));
      if (input.kind == Kind::Cut)
        _line.erase(Move::Left);
    }
    break;
  case Kind::Accept:
    return Did::Accepted;
  case Kind::Cancel:
    return Did::Cancelled;
  case Kind::Insert:
  case Kind::Compose:
  case Kind::Next:
    break;
  }
  return Did::Changed;
}

size_t PhTextEntry::placeAt(float x) const {
  if (_places.empty())
    return 0;
  const auto nearest = std::ranges::min_element(
      _places, {}, [&](float place) { return std::abs(place - x); });
  return static_cast<size_t>(nearest - _places.begin());
}

bool PhTextEntry::press(int pointer, float x, bool selectAll) {
  if (!_session || _line.isComposing())
    return false;
  if (selectAll) {
    _line.selectAll();
  } else {
    _pointer = pointer;
    _line.moveTo(placeAt(x));
  }
  return true;
}

bool PhTextEntry::drag(int pointer, float x) {
  if (!_session || _line.isComposing() || _pointer != pointer)
    return false;
  _line.moveTo(placeAt(x), true);
  return true;
}

void PhTextEntry::letGo(int pointer) {
  if (_pointer == pointer)
    _pointer = -1;
}

void PhTextEntry::place(const PhPanelPainter &painter, const std::string &text,
                        const Look &look) {
  // Where each character begins, and the last one ends; as it is shrunk.
  _places = painter.places(text, look.height);
  const float width = _places.back();
  _shrunk = width > look.room.width() && width > 0.0f
                ? look.room.width() / width
                : 1.0f;
  for (float &place : _places)
    place = look.room.x() + place * _shrunk;
}

void PhTextEntry::paint(PhPanelPainter &painter, const PhVector2f &size,
                        const Look &look) {
  if (!_session)
    return;
  const std::string shown = _line.shown();
  place(painter, shown, look);
  const PhRectf &room = look.room;
  const float line =
      std::min(look.height * _shrunk * 1.35f, room.height() - 4.0f);
  const float top = room.y() + (room.height() - line) * 0.5f;
  const auto spanOf = [&](PhLineEditor::Span span) {
    const float from = _places[std::min(span.from, _places.size() - 1)];
    const float to = _places[std::min(span.to, _places.size() - 1)];
    return PhRectf{from, top, to - from, line};
  };
  if (const auto selection = _line.shownSelection(); !selection.empty())
    painter.rect(spanOf(selection), look.selected);
  painter.text(shown, room, look.height, look.text, PhTextAlign::Left);
  if (_line.isComposing()) {
    const PhRectf under = spanOf(_line.shownComposition());
    painter.rect({under.x(), top + line - 2.0f, under.width(), 2.0f},
                 look.text);
  }
  const size_t at = _line.shownCaret();
  const PhRectf caret = spanOf({at, at});
  painter.rect({caret.x() - 1.0f, top, 2.0f, line}, look.caret);
  _session->tell({caret.x() / size.x(), top / size.y(), 0.0f, line / size.y()});
}
