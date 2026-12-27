#pragma once

#include "common/PhEditorApi.hpp"
#include <core/PhVectorPath.hpp>
#include <math/PhVector.hpp>
#include <render/PhVectorShape2d.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>

#include <cstddef>
#include <optional>
#include <span>
#include <vector>

class PhLayer;
class PhObject;

// What a morph (PhMorphMotions) goes from and to: the shapes of a layer, or of
// all that is under it, taken apart into single outlines with the holes in
// them, and which of the one side becomes which of the other.
namespace PhMorphPieces {

using Shape = PhShapeLayerComponent;

// ── Where layers are ─────────────────────────────────────────────────────────

struct Placing {
  PhVector2f position, scale, size, pivot;
  double rotation = 0.0; // degrees

  static Placing of(const PhLayer &layer);
  // From its (0, 0)-(1, 1) to its own places, its pivot being (0, 0).
  PhVectorTransform rect() const;
  // From its (0, 0)-(1, 1) to where its parent has it.
  PhVectorTransform transform() const;
};
// Of what is under it.
PhVectorTransform worldOf(const PhLayer &layer);
// From its (0, 0)-(1, 1).
PH_EDITOR_API PhVectorTransform placesOf(const PhLayer &layer);

// ── Pieces ───────────────────────────────────────────────────────────────────

// An outline and the holes in it, all in the (0, 0)-(1, 1) of the layer.
struct Piece {
  PhLayer *layer = nullptr;
  Shape *shape = nullptr;
  PhVectorShape2d outline;
  std::vector<PhVectorShape2d> holes;
  std::vector<PhLayer *> holeLayers; // where each of them has one
  bool isMade = false;               // by the modifiers of the shape
};

bool isClosed(const Shape &shape);
// Whether a layer somewhere under it has a Shape.
bool hasShapeUnder(const PhLayer &layer);

// The layers of the holes in a shape, where that is all its Merge does: each a
// plain one right under it that it takes away. None without a Merge, and
// nothing where it is another matter.
PH_EDITOR_API std::optional<std::vector<PhLayer *>>
holesOf(const PhLayer &layer);

// The layers whose shapes an object is: the one it is or is on, or else all
// that are drawn under it, in that order.
PH_EDITOR_API std::vector<PhLayer *> layersOf(PhObject &object);

// What a shape is made of to turn into something: itself and its holes, its
// other modifiers going on with whatever it is; or as asDrawn() where its Merge
// does more than holes.
PH_EDITOR_API std::vector<Piece> piecesOf(PhLayer &layer);
// What is seen of it, with what its modifiers make of it.
PH_EDITOR_API std::vector<Piece> asDrawn(PhLayer &layer);

// ── Which becomes which ──────────────────────────────────────────────────────

struct Pair {
  size_t from = 0;
  size_t to = 0;
  bool isFirst = true; // of what `from` becomes: the others are copies of it
  bool stays = true;   // the one that is `to` in the end, of several
};
// Each of them is in one at least, and ordered by what they are from. The
// nearest and most alike go together, but so that what lies over something else
// in the end is drawn after it.
PH_EDITOR_API std::vector<Pair> paired(std::span<const Piece> from,
                                       std::span<const Piece> to);
// For each of `from` its place in `to`, or -1.
std::vector<int> pairedHoles(std::span<const PhVectorShape2d> from,
                             std::span<const PhVectorShape2d> to);

} // namespace PhMorphPieces
