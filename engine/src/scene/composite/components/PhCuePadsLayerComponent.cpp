#include "scene/composite/components/PhCuePadsLayerComponent.hpp"

#include "reflection/PhReflection.hpp"
#include "render/PhPanelPainter.hpp"
#include "resource/control/PhCueGridResource.hpp"
#include "scene/PhPointerRouting.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <chrono>

namespace {

// Twice a second.
bool isLit() {
  using namespace std::chrono;
  return duration_cast<milliseconds>(steady_clock::now().time_since_epoch())
                 .count() /
             250 % 2 ==
         0;
}

// The names go in a column and a line of their own, narrower and lower than
// the cells.
struct Places {
  float left = 0.0f;
  float top = 0.0f;
  float wide = 0.0f;
  float high = 0.0f;

  Places(const PhCueLayout &layout, const PhVector2f &size) {
    const auto columns = static_cast<float>(layout.tracks.size());
    const auto rows = static_cast<float>(layout.rows.size());
    left = size.x() * std::min(0.28f, 1.0f / (columns + 1.0f));
    top = size.y() * std::min(0.12f, 0.6f / (rows + 0.6f));
    wide = columns > 0.0f ? (size.x() - left) / columns : 0.0f;
    high = rows > 0.0f ? (size.y() - top) / rows : 0.0f;
  }
  PhRectf cell(int track, int row) const {
    return {left + static_cast<float>(track) * wide,
            top + static_cast<float>(row) * high, wide, high};
  }
  // -1 for the names, and for what is beyond the last.
  int trackAt(float x) const {
    return x < left || wide <= 0.0f ? -1 : static_cast<int>((x - left) / wide);
  }
  int rowAt(float y) const {
    return y < top || high <= 0.0f ? -1 : static_cast<int>((y - top) / high);
  }
};

} // namespace

struct PhCuePadsLayerComponent::Impl {
  PhRef<PhCueGridResource> grid;

  // As it was painted.
  std::shared_ptr<const PhCueLayout> layout;
  uint64_t revision = 0;
  bool lit = false;
};

PhCuePadsLayerComponent::PhCuePadsLayerComponent()
    : _impl(std::make_unique<Impl>()) {}
PhCuePadsLayerComponent::~PhCuePadsLayerComponent() = default;

PhRef<PhCueGridResource> PhCuePadsLayerComponent::grid() const {
  return _impl->grid.shared();
}
void PhCuePadsLayerComponent::setGrid(PhRef<PhCueGridResource> grid) {
  if (_impl->grid.shared() == grid.shared())
    return;
  _impl->grid = grid.shared();
  touch();
  notifyPropertyChanged("grid");
}

void PhCuePadsLayerComponent::onUpdateContent() {
  if (const auto grid = _impl->grid.shared()) {
    const auto state = grid->state();
    const bool waits = std::ranges::any_of(state->tracks, [](const auto &one) {
      return one.waiting >= 0 || one.isStopping;
    });
    const bool lit = waits && isLit();
    const uint64_t revision = grid->stateRevision();
    const auto layout = grid->layout();
    if (lit != _impl->lit || revision != _impl->revision ||
        layout != _impl->layout) {
      _impl->lit = lit;
      _impl->revision = revision;
      _impl->layout = layout;
      touch();
    }
  }
  PhControlLayerComponent::onUpdateContent();
}

void PhCuePadsLayerComponent::pointed(const PhLayerPointer &pointer) {
  const auto grid = _impl->grid.shared();
  if (pointer.phase != PhScenePointer::Phase::Press || !grid)
    return;
  const auto layout = grid->layout();
  const Places places(*layout, pointer.size);
  const int track = places.trackAt(pointer.at.x());
  const int row = places.rowAt(pointer.at.y());
  if (track >= static_cast<int>(layout->tracks.size()) ||
      row >= static_cast<int>(layout->rows.size()))
    return;
  if (track < 0 && row < 0)
    grid->stopAll();
  else if (track < 0)
    grid->launch(row);
  else if (row < 0)
    grid->stopTrack(track);
  else
    grid->launchCell(track, row);
}

void PhCuePadsLayerComponent::paint(PhPanelPainter &painter,
                                    const PhVector2f &size) const {
  const float round = std::min(8.0f, std::min(size.x(), size.y()) * 0.18f);
  painter.rect({0.0f, 0.0f, size.x(), size.y()}, background(), round);
  const auto grid = _impl->grid.shared();
  if (!grid) {
    painter.text(label(), {6.0f, 0.0f, size.x() - 12.0f, size.y()},
                 letters(size), textColor());
    return;
  }
  const auto layout = grid->layout();
  const auto state = grid->state();
  const Places places(*layout, size);
  const float gap = std::min(std::min(places.wide, places.high) * 0.08f, 3.0f);
  const float height = textSize() > 0.0f ? textSize()
                                         : std::clamp(places.high * 0.34f, 8.0f,
                                                      size.y() * 0.06f + 6.0f);
  const PhColor quiet = mix(background(), textColor(), 0.10f);
  const PhColor paused = mix(background(), textColor(), 0.55f);
  const auto inside = [&](const PhRectf &of) {
    return PhRectf{of.x() + gap, of.y() + gap,
                   std::max(0.0f, of.width() - 2.0f * gap),
                   std::max(0.0f, of.height() - 2.0f * gap)};
  };
  const auto written = [&](const PhRectf &in) {
    return PhRectf{in.x() + 4.0f, in.y(), std::max(0.0f, in.width() - 8.0f),
                   in.height()};
  };
  // How a place looks that plays, waits, or neither, with how far it is.
  const auto pad = [&](const PhRectf &at, bool plays, bool waits,
                       float progress) {
    painter.rect(at, plays ? mix(background(), color(), 0.45f) : quiet, round);
    if (plays && progress >= 0.0f)
      painter.rect({at.x(), at.y(), at.width() * progress, at.height()},
                   color(), std::min(round, at.width() * progress * 0.5f));
    if (waits)
      painter.frame(at, 2.0f, _impl->lit ? textColor() : quiet, round);
  };

  painter.text("■", written(inside({0.0f, 0.0f, places.left, places.top})),
               height, paused);
  for (size_t i = 0; i < layout->tracks.size(); ++i) {
    const auto track = static_cast<int>(i);
    const bool stops =
        i < state->tracks.size() && state->tracks[i].isStopping && _impl->lit;
    painter.text(layout->tracks[i].name,
                 written(inside({places.cell(track, 0).x(), 0.0f, places.wide,
                                 places.top})),
                 height, stops ? color() : textColor());
  }
  for (size_t r = 0; r < layout->rows.size(); ++r) {
    const auto row = static_cast<int>(r);
    const PhRectf name =
        inside({0.0f, places.cell(0, row).y(), places.left, places.high});
    pad(name, state->row == row, state->waitingRow == row,
        static_cast<float>(state->rowProgress));
    painter.text(layout->rows[r].name.empty() ? std::to_string(r + 1)
                                              : layout->rows[r].name,
                 written(name), height, textColor(), PhTextAlign::Left);
    for (size_t t = 0; t < layout->tracks.size(); ++t) {
      const auto track = static_cast<int>(t);
      const PhCueCell *cell = layout->cell(track, row);
      if (!cell)
        continue;
      const PhRectf at = inside(places.cell(track, row));
      PhCueGridState::Track now;
      if (t < state->tracks.size())
        now = state->tracks[t];
      pad(at, now.row == row, now.waiting == row,
          static_cast<float>(now.progress));
      const bool stops = cell->kind == PhCueCellKind::Stop;
      painter.text(stops ? "■" : cell->label(), written(at), height,
                   stops ? paused : textColor());
    }
  }
}

PH_REGISTRATION {
  PhType<PhCuePadsLayerComponent>("CuePadsLayerComponent")
      .module("SceneComposite")
      .constructor<>()
      .base<PhControlLayerComponent>()
      .typeMeta(PhMeta::NodePreset, "Cue Pads")
      .typeMeta(PhMeta::PresetCategory, "Control")
      .typeMeta(PhMeta::Description,
                "A Cue Grid to press: a cell starts by itself, a row by its "
                "name, a track stops by its name, and all of them by the "
                "square in the corner. It works while a Cue Grid node plays "
                "the grid.")
      .property("grid", &PhCuePadsLayerComponent::grid,
                &PhCuePadsLayerComponent::setGrid)
      .meta(PhMeta::Description, "The Cue Grid asset.");
}
