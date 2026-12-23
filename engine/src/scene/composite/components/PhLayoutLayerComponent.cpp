#include "scene/composite/components/PhLayoutLayerComponent.hpp"

#include "core/PhRef.hpp"
#include "reflection/PhReflection.hpp"
#include "scene/PhSceneMeta.hpp"
#include "scene/composite/PhLayer.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <vector>

namespace {

// A column of the layout, or a row of it.
struct Track {
  float own = 0.0f; // the largest in it
  float share = 0.0f;
  float at = 0.0f;
  float length = 0.0f;
};

// From one end of the room to the other, `spacing` between them.
void arrange(std::vector<Track> &tracks, float from, float room, float spacing,
             PhLayoutPack pack) {
  const auto count = static_cast<float>(tracks.size());
  float shares = 0.0f;
  float rest = room - spacing * (count - 1.0f);
  for (const Track &track : tracks) {
    if (track.share > 0.0f)
      shares += track.share;
    else
      rest -= track.own;
  }
  // Too many go on past the end.
  rest = std::max(rest, 0.0f);
  float at = from;
  if (shares <= 0.0f) {
    if (pack == PhLayoutPack::Center)
      at += rest * 0.5f;
    else if (pack == PhLayoutPack::End)
      at += rest;
    else if (pack == PhLayoutPack::SpaceBetween && count > 1.0f)
      spacing += rest / (count - 1.0f);
  }
  for (Track &track : tracks) {
    track.at = at;
    track.length = track.share > 0.0f ? rest * track.share / shares : track.own;
    at += track.length + spacing;
  }
}

} // namespace

struct PhLayoutLayerComponent::Impl {
  PhLayoutDirection direction = PhLayoutDirection::Row;
  int columns = 0;
  PhVector2f spacing{10.0f, 10.0f};
  PhVector2f padding{10.0f, 10.0f};
  bool fill = true;
  PhLayoutAlign align = PhLayoutAlign::Stretch;
  PhLayoutPack pack = PhLayoutPack::Start;

  // The layer they are on, only to be compared: it may be gone.
  const PhLayer *owner = nullptr;
  std::vector<PhRef<PhLayer>> placed;

  struct Place {
    PhLayer *layer = nullptr;
    PhLayerPlacement placement;
  };
  std::vector<Place> places(const PhLayer &node) const;

  // Those it placed that are none of `kept` go back to where they are of their
  // own; not one that another layout has by now.
  void release(const std::vector<Place> &kept) {
    for (const PhRef<PhLayer> &each : placed) {
      PhLayer *layer = each.get();
      if (layer && layer->parent() == owner &&
          std::ranges::find(kept, layer, &Place::layer) == kept.end())
        layer->setPlacement(std::nullopt);
    }
    placed.clear();
  }
};

std::vector<PhLayoutLayerComponent::Impl::Place>
PhLayoutLayerComponent::Impl::places(const PhLayer &node) const {
  struct Item {
    PhLayer *layer;
    float share;
    bool keepsSize;
  };
  std::vector<Item> items;
  for (size_t i = 0; i < node.childCount(); ++i) {
    PhLayer *child = node.getChild(i);
    if (!child->isShown() || child->hasFlag(PhNodeFlag::EditorOnly))
      continue;
    Item item{child, fill ? 1.0f : 0.0f, false};
    bool leftOut = false;
    for (size_t c = 0; c < child->componentCount(); ++c) {
      const auto component = child->getComponentShared(c);
      if (!component || !component->isEnabled())
        continue;
      item.keepsSize |= component->keepsLayerSize();
      if (const auto *own = dynamic_cast<const PhLayoutItemLayerComponent *>(
              component.get())) {
        item.share = own->share();
        leftOut = own->leftOut();
      }
    }
    if (!leftOut)
      items.push_back(item);
  }
  std::vector<Place> out;
  if (items.empty())
    return out;

  // A row is a grid of one, and so is a column.
  size_t across = items.size();
  if (direction == PhLayoutDirection::Column)
    across = 1;
  else if (direction == PhLayoutDirection::Grid)
    across = columns > 0 ? static_cast<size_t>(columns)
                         : static_cast<size_t>(std::ceil(
                               std::sqrt(static_cast<double>(items.size()))));
  const size_t down = (items.size() + across - 1) / across;
  // The axis they follow each other along; a grid has none of its own.
  const int along = direction == PhLayoutDirection::Row      ? 0
                    : direction == PhLayoutDirection::Column ? 1
                                                             : -1;

  std::array<std::vector<Track>, 2> tracks{std::vector<Track>(across),
                                           std::vector<Track>(down)};
  const auto trackOf = [&](size_t item, int axis) -> Track & {
    return axis == 0 ? tracks[0][item % across] : tracks[1][item / across];
  };
  for (size_t i = 0; i < items.size(); ++i)
    for (int axis : {0, 1}) {
      Track &track = trackOf(i, axis);
      track.own = std::max(track.own, items[i].layer->ownSize()[axis]);
      track.share = std::max(track.share, items[i].share);
    }
  const PhVector2f &size = node.size();
  for (int axis : {0, 1}) {
    // Across, a row has all of the room; a column of a grid with nothing in it
    // is one like the others.
    if (along == 1 - axis)
      tracks[axis].front().share = 1.0f;
    else if (fill)
      for (size_t t = items.size(); axis == 0 && t < across; ++t)
        tracks[0][t].share = 1.0f;
    arrange(tracks[axis], padding[axis], size[axis] - 2.0f * padding[axis],
            spacing[axis], pack);
  }

  out.reserve(items.size());
  for (size_t i = 0; i < items.size(); ++i) {
    const Item &item = items[i];
    PhVector2f from{0.0f, 0.0f};
    PhVector2f length = item.layer->ownSize();
    std::array<bool, 2> decided{false, false};
    for (int axis : {0, 1}) {
      const Track &track = trackOf(i, axis);
      PhLayoutAlign how = align;
      if (axis == along)
        how = item.share > 0.0f ? PhLayoutAlign::Stretch : PhLayoutAlign::Start;
      if (how == PhLayoutAlign::Stretch && item.keepsSize)
        how = PhLayoutAlign::Center;
      if (how == PhLayoutAlign::Stretch) {
        // Never nothing: what is drawn is divided by it.
        length[axis] = std::max(track.length, 1.0f);
        decided[axis] = true;
      }
      const float left = track.length - length[axis];
      from[axis] = track.at + (how == PhLayoutAlign::Center ? left * 0.5f
                               : how == PhLayoutAlign::End  ? left
                                                            : 0.0f);
    }
    // From the top-left down, to where its pivot is from the parent's, up.
    const PhVector2f &pivot = item.layer->pivot();
    PhLayerPlacement placement;
    placement.position = {from.x() + pivot.x() * length.x() -
                              node.pivot().x() * size.x(),
                          (1.0f - node.pivot().y()) * size.y() - from.y() -
                              (1.0f - pivot.y()) * length.y()};
    if (decided[0])
      placement.width = length.x();
    if (decided[1])
      placement.height = length.y();
    out.push_back({item.layer, placement});
  }
  return out;
}

PhLayoutLayerComponent::PhLayoutLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhLayoutLayerComponent::~PhLayoutLayerComponent() = default;

void PhLayoutLayerComponent::setDirection(PhLayoutDirection direction) {
  if (_impl->direction == direction)
    return;
  _impl->direction = direction;
  notifyPropertyChanged("direction");
}
PhLayoutDirection PhLayoutLayerComponent::direction() const {
  return _impl->direction;
}

void PhLayoutLayerComponent::setColumns(int columns) {
  columns = std::clamp(columns, 0, 1000);
  if (_impl->columns == columns)
    return;
  _impl->columns = columns;
  notifyPropertyChanged("columns");
}
int PhLayoutLayerComponent::columns() const { return _impl->columns; }

void PhLayoutLayerComponent::setSpacing(const PhVector2f &spacing) {
  if (_impl->spacing == spacing)
    return;
  _impl->spacing = spacing;
  notifyPropertyChanged("spacing");
}
const PhVector2f &PhLayoutLayerComponent::spacing() const {
  return _impl->spacing;
}

void PhLayoutLayerComponent::setPadding(const PhVector2f &padding) {
  if (_impl->padding == padding)
    return;
  _impl->padding = padding;
  notifyPropertyChanged("padding");
}
const PhVector2f &PhLayoutLayerComponent::padding() const {
  return _impl->padding;
}

void PhLayoutLayerComponent::setFill(bool fill) {
  if (_impl->fill == fill)
    return;
  _impl->fill = fill;
  notifyPropertyChanged("fill");
}
bool PhLayoutLayerComponent::fill() const { return _impl->fill; }

void PhLayoutLayerComponent::setAlign(PhLayoutAlign align) {
  if (_impl->align == align)
    return;
  _impl->align = align;
  notifyPropertyChanged("align");
}
PhLayoutAlign PhLayoutLayerComponent::align() const { return _impl->align; }

void PhLayoutLayerComponent::setPack(PhLayoutPack pack) {
  if (_impl->pack == pack)
    return;
  _impl->pack = pack;
  notifyPropertyChanged("pack");
}
PhLayoutPack PhLayoutLayerComponent::pack() const { return _impl->pack; }

PhVector2f PhLayoutLayerComponent::preferredLayerSize() const {
  const auto *node = layer();
  const auto *parent = node ? node->parent() : nullptr;
  return parent ? parent->size() : PhVector2f{0.0f, 0.0f};
}

bool PhLayoutLayerComponent::hasLiveContent() const {
  const auto *node = layer();
  return node && std::ranges::any_of(
                     _impl->places(*node), [](const Impl::Place &place) {
                       return place.layer->placement() != place.placement;
                     });
}

void PhLayoutLayerComponent::onUpdateContent() {
  auto *node = layer();
  if (!node)
    return;
  const auto places = _impl->places(*node);
  _impl->release(places);
  for (const Impl::Place &place : places) {
    place.layer->setPlacement(place.placement);
    _impl->placed.emplace_back(place.layer);
  }
}

void PhLayoutLayerComponent::onOwnerChanged() {
  _impl->release({});
  _impl->owner = layer();
}

void PhLayoutLayerComponent::onEnabledChanged(bool enabled) {
  PhLayerComponent::onEnabledChanged(enabled);
  if (!enabled)
    _impl->release({});
}

void PhLayoutItemLayerComponent::setShare(float share) {
  share = std::max(share, 0.0f);
  if (_share == share)
    return;
  _share = share;
  notifyPropertyChanged("share");
}

void PhLayoutItemLayerComponent::setLeftOut(bool leftOut) {
  if (_leftOut == leftOut)
    return;
  _leftOut = leftOut;
  notifyPropertyChanged("leftOut");
}

PH_REGISTRATION {
  PhType<PhLayoutLayerComponent>("LayoutLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Layout")
      .typeMeta(PhMeta::PresetCategory, "Composite")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Places the layers inside it in a row, a column or a grid, in "
                "the order of the outliner.")
      .beginEnum<PhLayoutDirection>("LayoutDirection")
      .value("Row", PhLayoutDirection::Row)
      .value("Column", PhLayoutDirection::Column)
      .value("Grid", PhLayoutDirection::Grid)
      .endEnum()
      .property("direction", &PhLayoutLayerComponent::direction,
                &PhLayoutLayerComponent::setDirection)
      .property("columns", &PhLayoutLayerComponent::columns,
                &PhLayoutLayerComponent::setColumns)
      .meta(PhMeta::EditorVisibleWhen, "direction")
      .meta(PhMeta::EditorVisibleEquals, PhLayoutDirection::Grid)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Description,
            "How many across. 0 makes it about as many as there are down.")
      .property("fill", &PhLayoutLayerComponent::fill,
                &PhLayoutLayerComponent::setFill)
      .meta(PhMeta::Description,
            "The layers share the room there is. Off, each is its own size.")
      .beginEnum<PhLayoutAlign>("LayoutAlign")
      .value("Start", PhLayoutAlign::Start)
      .value("Center", PhLayoutAlign::Center)
      .value("End", PhLayoutAlign::End)
      .value("Stretch", PhLayoutAlign::Stretch)
      .endEnum()
      .property("align", &PhLayoutLayerComponent::align,
                &PhLayoutLayerComponent::setAlign)
      .meta(PhMeta::Description,
            "Where each sits across the row or the column, or in its cell of "
            "the grid. Stretch makes it as large as there is room.")
      .beginEnum<PhLayoutPack>("LayoutPack")
      .value("Start", PhLayoutPack::Start)
      .value("Center", PhLayoutPack::Center)
      .value("End", PhLayoutPack::End)
      .value("SpaceBetween", PhLayoutPack::SpaceBetween)
      .endEnum()
      .property("pack", &PhLayoutLayerComponent::pack,
                &PhLayoutLayerComponent::setPack)
      .meta(PhMeta::EditorVisibleWhen, "fill")
      .meta(PhMeta::EditorVisibleEquals, false)
      .meta(PhMeta::Description, "Where the room goes that no layer takes.")
      .property("spacing", &PhLayoutLayerComponent::spacing,
                &PhLayoutLayerComponent::setSpacing)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Decimals, 1)
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description, "Between them, across and down.")
      .property("padding", &PhLayoutLayerComponent::padding,
                &PhLayoutLayerComponent::setPadding)
      .meta(PhMeta::Unit, "px")
      .meta(PhMeta::Decimals, 1)
      .meta(PhMeta::Step, 1.0)
      .meta(PhMeta::Description,
            "Around them all: at the sides, and at the top and bottom.");

  PhType<PhLayoutItemLayerComponent>("LayoutItemLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhLayerComponent>()
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "What the Layout this layer is in does with it, where that is "
                "to differ from the others.")
      .property("share", &PhLayoutItemLayerComponent::share,
                &PhLayoutItemLayerComponent::setShare)
      .meta(PhMeta::Min, 0.0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How much of the room it takes: 2 is twice what 1 is. 0 keeps its "
            "own size.")
      .property("leftOut", &PhLayoutItemLayerComponent::leftOut,
                &PhLayoutItemLayerComponent::setLeftOut)
      .meta(PhMeta::Description,
            "Not placed, and no room is kept for it: a background.");
}
