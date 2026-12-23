#include "scene/composite/components/PhListLayerComponent.hpp"

#include "core/PhCodePoints.hpp"
#include "graph/PhGraphValue.hpp"
#include "reflection/PhReflection.hpp"
#include "render/PhPanelPainter.hpp"
#include "resource/control/PhTableResource.hpp"
#include "scene/PhPointerRouting.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhRowScroll.hpp"

#include <algorithm>
#include <cmath>
#include <limits>

namespace {

using Phase = PhScenePointer::Phase;

// Of a table, how many rows say how wide the columns are.
constexpr int64_t kRowsMeasured = 200;

// About how wide it is, in letters: a Japanese one is as wide as two.
size_t widthOf(const std::string &text) {
  const std::u32string points = phCodePoints(text);
  return points.size() +
         static_cast<size_t>(std::ranges::count_if(
             points, [](char32_t point) { return point >= 0x1100; }));
}

} // namespace

struct PhListLayerComponent::Impl {
  std::vector<std::string> items{"One", "Two", "Three"};
  int value = -1;
  PhRef<PhTableResource> table;
  std::vector<std::string> columns;
  bool header = true;
  float rowHeight = 0.0f;

  // Of the table, as it was seen last.
  uint64_t tableSeen = std::numeric_limits<uint64_t>::max();
  int64_t rows = 0;
  std::vector<std::string> shown;
  std::vector<float> wide; // of 1
  std::string selected;

  PhRowScroll scroll;
  bool reveal = false; // the chosen row, once its place is known
  int pointer = -1;
  PhVector2f from{0.0f, 0.0f};
  float begun = 0.0f;
  bool scrolling = false;

  bool hasHeader() const { return header && table.shared() && !shown.empty(); }

  void lookAtTable() {
    const auto from = table.shared();
    shown.clear();
    wide.clear();
    rows = from ? from->rowCount() : 0;
    if (!from)
      return;
    const std::vector<std::string> all = from->columns();
    if (columns.empty())
      shown = all;
    else
      for (const std::string &name : columns)
        if (std::ranges::find(all, name) != all.end())
          shown.push_back(name);
    float sum = 0.0f;
    for (const std::string &name : shown) {
      size_t longest = header ? widthOf(name) : 0;
      for (int64_t row = 0; row < std::min(rows, kRowsMeasured); ++row)
        longest =
            std::max(longest, widthOf(phValueText(from->value(row, name))));
      // And some room to the next.
      wide.push_back(std::clamp(static_cast<float>(longest), 4.0f, 24.0f) +
                     2.0f);
      sum += wide.back();
    }
    for (float &each : wide)
      each /= sum;
  }

  std::string textOf(int64_t row, size_t column) const {
    if (row < 0)
      return {};
    if (const auto from = table.shared())
      return column < shown.size()
                 ? phValueText(from->value(row, shown[column]))
                 : std::string();
    return static_cast<size_t>(row) < items.size()
               ? items[static_cast<size_t>(row)]
               : std::string();
  }
  int64_t count() const {
    return table.shared() ? rows : static_cast<int64_t>(items.size());
  }
};

PhListLayerComponent::PhListLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhListLayerComponent::~PhListLayerComponent() = default;

int PhListLayerComponent::value() const { return _impl->value; }
std::string PhListLayerComponent::selected() const { return _impl->selected; }
int PhListLayerComponent::rowCount() const {
  return static_cast<int>(
      std::min<int64_t>(_impl->count(), std::numeric_limits<int>::max()));
}

// What the chosen row says, after anything it follows from.
void PhListLayerComponent::renewed() {
  touch();
  std::string now = _impl->textOf(_impl->value, 0);
  if (now == _impl->selected)
    return;
  _impl->selected = std::move(now);
  notifyPropertyChanged("selected");
}

void PhListLayerComponent::setValue(int value) {
  value = std::max(-1, value);
  if (_impl->value == value)
    return;
  _impl->value = value;
  _impl->reveal = true;
  renewed();
  tell("value", PhVariant(value));
}

const std::vector<std::string> &PhListLayerComponent::items() const {
  return _impl->items;
}
void PhListLayerComponent::setItems(const std::vector<std::string> &items) {
  if (_impl->items == items)
    return;
  _impl->items = items;
  renewed();
  notifyPropertyChanged("items");
}

PhRef<PhTableResource> PhListLayerComponent::table() const {
  return _impl->table.shared();
}
void PhListLayerComponent::setTable(PhRef<PhTableResource> table) {
  if (_impl->table.shared() == table.shared())
    return;
  _impl->table = table.shared();
  _impl->lookAtTable();
  _impl->tableSeen = std::numeric_limits<uint64_t>::max();
  renewed();
  notifyPropertyChanged("table");
}

const std::vector<std::string> &PhListLayerComponent::columns() const {
  return _impl->columns;
}
void PhListLayerComponent::setColumns(const std::vector<std::string> &columns) {
  if (_impl->columns == columns)
    return;
  _impl->columns = columns;
  _impl->lookAtTable();
  renewed();
  notifyPropertyChanged("columns");
}

bool PhListLayerComponent::header() const { return _impl->header; }
void PhListLayerComponent::setHeader(bool header) {
  if (_impl->header == header)
    return;
  _impl->header = header;
  _impl->lookAtTable();
  touch();
  notifyPropertyChanged("header");
}

float PhListLayerComponent::rowHeight() const { return _impl->rowHeight; }
void PhListLayerComponent::setRowHeight(float pixels) {
  pixels = std::isfinite(pixels) ? std::max(0.0f, pixels) : 0.0f;
  if (_impl->rowHeight == pixels)
    return;
  _impl->rowHeight = pixels;
  touch();
  notifyPropertyChanged("rowHeight");
}

float PhListLayerComponent::scrolled() const { return _impl->scroll.at; }

namespace {

struct Rows {
  float letters = 0.0f;
  float each = 0.0f;
  PhRectf room; // under the header
};

Rows rowsOf(const PhVector2f &size, float textSize, float rowHeight,
            bool header) {
  Rows rows;
  rows.each = std::max(8.0f, rowHeight > 0.0f
                                 ? rowHeight
                                 : (textSize > 0.0f ? textSize : 16.0f) * 2.2f);
  rows.letters =
      textSize > 0.0f ? textSize : std::min(rows.each * 0.46f, 48.0f);
  const float top = header ? rows.each : 4.0f;
  rows.room = {4.0f, top, std::max(0.0f, size.x() - 8.0f),
               std::max(0.0f, size.y() - top - 4.0f)};
  return rows;
}

} // namespace

void PhListLayerComponent::onUpdateContent() {
  if (const auto table = _impl->table.shared())
    if (const uint64_t changes = table->changes();
        changes != _impl->tableSeen) {
      _impl->tableSeen = changes;
      _impl->lookAtTable();
      renewed();
    }
  if (const auto *node = layer()) {
    const Rows rows =
        rowsOf(node->size(), textSize(), _impl->rowHeight, _impl->hasHeader());
    PhRowScroll &scroll = _impl->scroll;
    const float before = scroll.at;
    scroll.measure(static_cast<float>(_impl->count()) * rows.each,
                   rows.room.height());
    if (_impl->reveal && _impl->value >= 0 && _impl->value < _impl->count()) {
      const float top = static_cast<float>(_impl->value) * rows.each;
      scroll.show(top, top + rows.each);
      _impl->reveal = false;
    }
    if (scroll.at != before)
      touch();
  }
  PhControlLayerComponent::onUpdateContent();
}

void PhListLayerComponent::pointed(const PhLayerPointer &pointer) {
  const Rows rows =
      rowsOf(pointer.size, textSize(), _impl->rowHeight, _impl->hasHeader());
  PhRowScroll &scroll = _impl->scroll;
  if (pointer.phase == Phase::Scroll) {
    if (scroll.to(scroll.at - pointer.scroll.y() * rows.each * 1.5f))
      touch();
    return;
  }
  if (pointer.phase == Phase::Press) {
    if (_impl->pointer != -1)
      return;
    _impl->pointer = pointer.pointer;
    _impl->from = pointer.at;
    _impl->begun = scroll.at;
    _impl->scrolling = false;
    return;
  }
  if (_impl->pointer != pointer.pointer)
    return;
  if (pointer.phase == Phase::Move) {
    const float away = std::hypot(pointer.at.x() - _impl->from.x(),
                                  pointer.at.y() - _impl->from.y());
    _impl->scrolling = _impl->scrolling || away > PhRowScroll::kStill;
    if (_impl->scrolling &&
        scroll.to(_impl->begun + _impl->from.y() - pointer.at.y()))
      touch();
    return;
  }
  _impl->pointer = -1;
  // Where it was pressed, not where the finger rolled to.
  if (pointer.phase != Phase::Release || _impl->scrolling ||
      !rows.room.contains(_impl->from))
    return;
  const auto row = static_cast<int64_t>(
      std::floor((_impl->from.y() - rows.room.y() + scroll.at) / rows.each));
  if (row >= 0 && row < _impl->count())
    setValue(static_cast<int>(row));
}

void PhListLayerComponent::onStop() {
  _impl->pointer = -1;
  PhControlLayerComponent::onStop();
}

void PhListLayerComponent::paint(PhPanelPainter &painter,
                                 const PhVector2f &size) const {
  const float round = std::min(8.0f, std::min(size.x(), size.y()) * 0.18f);
  painter.rect({0.0f, 0.0f, size.x(), size.y()}, background(), round);
  const bool header = _impl->hasHeader();
  const Rows rows = rowsOf(size, textSize(), _impl->rowHeight, header);
  const PhRowScroll &scroll = _impl->scroll;
  const float side = 8.0f;
  const float wide =
      rows.room.width() - side * 2.0f - (scroll.isNeeded() ? 6.0f : 0.0f);
  const auto line = [&](float y, const PhColor &ink, auto &&textAt) {
    const size_t cells = _impl->table.shared() ? _impl->shown.size() : 1;
    float x = rows.room.x() + side;
    for (size_t i = 0; i < cells; ++i) {
      const float cell = _impl->table.shared() ? wide * _impl->wide[i] : wide;
      painter.text(textAt(i),
                   {x, y, cell - (i + 1 < cells ? 8.0f : 0.0f), rows.each},
                   rows.letters, ink, PhTextAlign::Left);
      x += cell;
    }
  };
  const PhColor faint = mix(background(), textColor(), 0.55f);
  if (header) {
    line(0.0f, faint, [&](size_t i) { return _impl->shown[i]; });
    painter.rect({rows.room.x(), rows.each - 1.0f, rows.room.width(), 1.0f},
                 mix(background(), textColor(), 0.25f));
  }
  if (_impl->count() == 0) {
    painter.text(label(), rows.room, rows.letters, faint);
    return;
  }
  if (rows.room.isEmpty())
    return;
  painter.clipTo(rows.room);
  const auto first = static_cast<int64_t>(std::floor(scroll.at / rows.each));
  const auto last = static_cast<int64_t>(
      std::ceil((scroll.at + rows.room.height()) / rows.each));
  for (int64_t row = std::max<int64_t>(0, first);
       row < std::min(_impl->count(), last); ++row) {
    const float y =
        rows.room.y() + static_cast<float>(row) * rows.each - scroll.at;
    const bool on = row == _impl->value;
    if (on)
      painter.rect(
          {rows.room.x(), y + 1.0f, rows.room.width(), rows.each - 2.0f},
          color(), std::max(0.0f, round - 3.0f));
    else if (row % 2 == 1)
      painter.rect({rows.room.x(), y, rows.room.width(), rows.each},
                   mix(background(), textColor(), 0.05f));
    line(y, on ? background().withAlpha(1.0f) : textColor(),
         [&](size_t i) { return _impl->textOf(row, i); });
  }
  if (scroll.isNeeded())
    painter.rect(scroll.bar(rows.room), textColor().withAlpha(0.45f), 2.0f);
  painter.clipNoMore();
}

PH_REGISTRATION {
  PhType<PhListLayerComponent>("ListLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhControlLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "List")
      .typeMeta(PhMeta::PresetCategory, "Control")
      .property("value", &PhListLayerComponent::value,
                &PhListLayerComponent::setValue)
      .meta(PhMeta::Min, -1)
      .meta(PhMeta::Description, "The row that is chosen, from 0. -1 is none.")
      .readOnlyProperty("selected", &PhListLayerComponent::selected)
      .meta(PhMeta::Description,
            "What the chosen row says, in the first of the columns shown.")
      .property("items", &PhListLayerComponent::items,
                &PhListLayerComponent::setItems)
      .meta(PhMeta::Description, "The rows, when there is no table.")
      .property("table", &PhListLayerComponent::table,
                &PhListLayerComponent::setTable)
      .meta(PhMeta::Description,
            "A Table whose rows to show instead. It is followed as it changes.")
      .property("columns", &PhListLayerComponent::columns,
                &PhListLayerComponent::setColumns)
      .meta(PhMeta::Description,
            "The columns of the table to show, in this order. Empty for all.")
      .property("header", &PhListLayerComponent::header,
                &PhListLayerComponent::setHeader)
      .meta(PhMeta::Description, "The names of the table's columns on top.")
      .property("rowHeight", &PhListLayerComponent::rowHeight,
                &PhListLayerComponent::setRowHeight)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Description, "0 goes by the size of the letters.")
      .method("rowCount", &PhListLayerComponent::rowCount)
      .meta(PhMeta::ReadOnly);
}
