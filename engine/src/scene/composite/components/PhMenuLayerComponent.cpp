#include "scene/composite/components/PhMenuLayerComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhPanelPainter.hpp"
#include "scene/PhPointerRouting.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhCanvasLayerComponent.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

using Phase = PhScenePointer::Phase;

constexpr float kGap = 3.0f; // between it and its list

float cornerOf(const PhVector2f &size) {
  return std::min(8.0f, std::min(size.x(), size.y()) * 0.18f);
}

// How much of the canvas there is above and below a layer, in the layer's
// pixels: what the list has to do with. Of one that is turned, as if it were
// not, by the corners of the canvas.
struct Room {
  float above = 0.0f;
  float below = std::numeric_limits<float>::max();
};
Room roomOf(const PhLayer &layer) {
  const PhLayer *canvas = &layer;
  while (canvas && !canvas->getComponent<PhCanvasLayerComponent>())
    canvas = canvas->parent();
  if (!canvas)
    return {};
  const PhMatrix4f into = layer.worldMatrix().inverse() * canvas->worldMatrix();
  const PhRectf all = canvas->localBounds();
  const float top = (1.0f - layer.pivot().y()) * layer.size().y();
  float highest = std::numeric_limits<float>::max();
  float lowest = std::numeric_limits<float>::lowest();
  for (const float x : {all.min().x(), all.max().x()})
    for (const float y : {all.min().y(), all.max().y()}) {
      const float at = top - (into(1, 0) * x + into(1, 1) * y + into(1, 3));
      highest = std::min(highest, at);
      lowest = std::max(lowest, at);
    }
  if (!std::isfinite(highest) || !std::isfinite(lowest))
    return {};
  return {std::max(0.0f, -highest), std::max(0.0f, lowest - layer.size().y())};
}

} // namespace

int PhMenuLayerComponent::value() const {
  return _items.empty()
             ? 0
             : std::clamp(_value, 0, static_cast<int>(_items.size()) - 1);
}

std::string PhMenuLayerComponent::selected() const {
  return _items.empty() ? std::string() : _items[static_cast<size_t>(value())];
}

void PhMenuLayerComponent::setValue(int given) {
  if (_value == given)
    return;
  const int before = value();
  _value = given;
  if (value() != before)
    tell("value", PhVariant(value()));
}

void PhMenuLayerComponent::setItems(const std::vector<std::string> &items) {
  if (_items == items)
    return;
  const int before = value();
  _items = items;
  _under = -1;
  if (_items.empty())
    close();
  else if (const auto *node = layer())
    setFirst(_first, node->size());
  touch();
  if (value() != before)
    tell("value", PhVariant(value()));
  notifyPropertyChanged("items");
}

PhMenuLayerComponent::List
PhMenuLayerComponent::listOf(const PhVector2f &size) const {
  List list;
  const auto *node = layer();
  if (!node || _items.empty())
    return list;
  const float height = letters(size);
  list.row = std::clamp(size.y(), height * 1.8f, height * 2.6f);
  const auto many = static_cast<int>(_items.size());
  const Room room = roomOf(*node);
  const auto fits = [&](float space) {
    const float rows = std::floor((space - kGap) / list.row);
    return static_cast<int>(std::clamp(rows, 0.0f, static_cast<float>(many)));
  };
  // Down, unless there is more of it to be seen the other way.
  const bool down = fits(room.below) >= fits(room.above);
  list.shown = std::max(1, fits(down ? room.below : room.above));
  list.top = down ? size.y() + kGap
                  : -kGap - list.row * static_cast<float>(list.shown);
  return list;
}

int PhMenuLayerComponent::itemAt(const PhLayerPointer &pointer) const {
  const List list = listOf(pointer.size);
  const float at = std::floor((pointer.at.y() - list.top) / list.row);
  if (pointer.at.x() < 0.0f || pointer.at.x() > pointer.size.x() ||
      !(at >= 0.0f && at < static_cast<float>(list.shown)))
    return -1;
  const int item = _first + static_cast<int>(at);
  return item < static_cast<int>(_items.size()) ? item : -1;
}

void PhMenuLayerComponent::setFirst(int first, const PhVector2f &size) {
  const int last =
      std::max(0, static_cast<int>(_items.size()) - listOf(size).shown);
  first = std::clamp(first, 0, last);
  if (_first == first)
    return;
  _first = first;
  touch();
}

void PhMenuLayerComponent::open(const PhVector2f &size) {
  _isOpen = true;
  // The chosen one in the middle, where it can be.
  setFirst(value() - listOf(size).shown / 2, size);
  touch();
}

void PhMenuLayerComponent::close() {
  _under = -1;
  if (!_isOpen)
    return;
  _isOpen = false;
  touch();
}

void PhMenuLayerComponent::pointed(const PhLayerPointer &pointer) {
  const auto under = [&](int item) {
    if (_under == item)
      return;
    _under = item;
    touch();
  };
  const bool isOnIt = pointer.at.x() >= 0.0f && pointer.at.y() >= 0.0f &&
                      pointer.at.x() <= pointer.size.x() &&
                      pointer.at.y() <= pointer.size.y();
  if (pointer.phase == Phase::Scroll) {
    if (_isOpen && pointer.scroll.y() != 0.0f)
      setFirst(_first - (pointer.scroll.y() > 0.0f ? 1 : -1), pointer.size);
    return;
  }
  if (pointer.phase == Phase::Press) {
    // One hand at a time.
    if (_pointer != -1 || _items.empty())
      return;
    _pointer = pointer.pointer;
    _opened = !_isOpen;
    _dragged = false;
    _from = pointer.at.y();
    if (_opened)
      open(pointer.size);
    else
      under(itemAt(pointer));
    _fromFirst = _first;
    return;
  }
  if (_pointer != pointer.pointer)
    return;
  if (pointer.phase == Phase::Move) {
    const List list = listOf(pointer.size);
    const float by = pointer.at.y() - _from;
    // A list that is longer than its room goes with the finger.
    if (!_opened && list.shown < static_cast<int>(_items.size()) &&
        (_dragged || std::abs(by) > list.row * 0.4f)) {
      _dragged = true;
      under(-1);
      setFirst(_fromFirst - static_cast<int>(std::lround(by / list.row)),
               pointer.size);
      return;
    }
    under(itemAt(pointer));
    return;
  }
  _pointer = -1;
  if (pointer.phase == Phase::Cancel) {
    under(-1);
    return;
  }
  const int chosen = itemAt(pointer);
  if (_dragged || (_opened && chosen < 0 && isOnIt)) {
    under(-1);
    return;
  }
  close();
  if (chosen >= 0)
    setValue(chosen);
}

void PhMenuLayerComponent::onStop() {
  _pointer = -1;
  close();
  PhControlLayerComponent::onStop();
}

void PhMenuLayerComponent::paint(PhPanelPainter &painter,
                                 const PhVector2f &size) const {
  const float round = cornerOf(size);
  const PhRectf all{0.0f, 0.0f, size.x(), size.y()};
  const PhColor edge = mix(background(), textColor(), 0.3f);
  painter.rect(all, background(), round);
  painter.frame(all, _isOpen ? 2.0f : 1.0f, _isOpen ? color() : edge, round);

  const float height = letters(size);
  const float pad = std::max(8.0f, height * 0.6f);
  const float arrow = height * 0.36f;
  const PhVector2f tip{size.x() - pad - arrow, size.y() * 0.5f};
  painter.area({{tip.x() - arrow, tip.y() - arrow * 0.5f},
                {tip.x() + arrow, tip.y() - arrow * 0.5f},
                {tip.x(), tip.y() + arrow * 0.7f}},
               mix(background(), textColor(), 0.7f));
  const float room = tip.x() - arrow - 2.0f * pad;
  if (label().empty()) {
    painter.text(selected(), {pad, 0.0f, room, size.y()}, height, textColor(),
                 PhTextAlign::Left);
  } else {
    const float half = (room - pad) * 0.5f;
    painter.text(label(), {pad, 0.0f, half, size.y()}, height,
                 mix(background(), textColor(), 0.7f), PhTextAlign::Left);
    painter.text(selected(), {2.0f * pad + half, 0.0f, half, size.y()}, height,
                 textColor(), PhTextAlign::Right);
  }
  if (!_isOpen)
    return;

  // Nothing of what is under it shows through.
  const List list = listOf(size);
  const auto many = static_cast<int>(_items.size());
  const PhRectf box{0.0f, list.top, size.x(),
                    list.row * static_cast<float>(list.shown)};
  painter.rect(box, background().withAlpha(1.0f), round);
  const bool isLonger = list.shown < many;
  for (int i = 0; i < list.shown && _first + i < many; ++i) {
    const int item = _first + i;
    const PhRectf row{2.0f, list.top + static_cast<float>(i) * list.row + 1.0f,
                      size.x() - 4.0f, list.row - 2.0f};
    const bool isUnder = item == _under;
    const bool isChosen = item == value();
    if (isUnder || isChosen)
      painter.rect(row, isUnder ? color() : mix(background(), color(), 0.35f),
                   std::max(0.0f, round - 2.0f));
    painter.text(_items[static_cast<size_t>(item)],
                 {pad, row.y(), size.x() - 2.0f * pad, row.height()}, height,
                 isUnder ? background().withAlpha(1.0f) : textColor(),
                 PhTextAlign::Left);
  }
  if (isLonger) {
    const float part = box.height() / static_cast<float>(many);
    painter.rect({size.x() - 6.0f,
                  box.y() + static_cast<float>(_first) * part + 2.0f, 3.0f,
                  static_cast<float>(list.shown) * part - 4.0f},
                 mix(background(), textColor(), 0.6f), 1.5f);
  }
  painter.frame(box, 1.0f, edge, round);
}

PH_REGISTRATION {
  PhType<PhMenuLayerComponent>("MenuLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhControlLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Menu")
      .typeMeta(PhMeta::PresetCategory, "Control")
      .property("items", &PhMenuLayerComponent::items,
                &PhMenuLayerComponent::setItems)
      .property("value", &PhMenuLayerComponent::value,
                &PhMenuLayerComponent::setValue)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description, "Which of them, from 0.")
      .readOnlyProperty("selected", &PhMenuLayerComponent::selected)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "The words of it.");
}
