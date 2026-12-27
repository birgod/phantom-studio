#pragma once

#include "common/PhEditorApi.hpp"
#include <core/PhVectorPath.hpp>
#include <math/PhVector.hpp>
#include <render/PhVectorShape2d.hpp>
#include <scene/composite/components/PhShapeLayerComponent.hpp>

#include <cstddef>
#include <memory>
#include <optional>
#include <span>
#include <vector>

class PhLayer;
class PhObject;

// What a morph (PhMorphMotions) goes from and to: the shapes of a layer, or of
// all that is under it, taken apart into single outlines with the holes in
// them, and which of the one side becomes which of the other. A text and an SVG
// are of shapes too: those they would be converted to.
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
  // Whose picture it is of, where `layer` is one of shapesOf() and in no scene.
  const PhLayer *picture = nullptr;
};
// From its (0, 0)-(1, 1) to the scene.
PH_EDITOR_API PhVectorTransform placesOf(const Piece &piece);

bool isClosed(const Shape &shape);
// Whether a layer somewhere under it has a Shape.
bool hasShapeUnder(const PhLayer &layer);

// The layers of the holes in a shape, where that is all its Merge does: each a
// plain one right under it that it takes away. None without a Merge, and
// nothing where it is another matter.
PH_EDITOR_API std::optional<std::vector<PhLayer *>>
holesOf(const PhLayer &layer);

// Whether a layer draws a text or an SVG.
PH_EDITOR_API bool isPicture(const PhLayer &layer);
// What that is made of, as it is seen just now: all under one layer, which is
// in no scene and goes right under the picture's. Null where there is nothing.
// Without its mattes.
std::unique_ptr<PhLayer> shapesOf(const PhLayer &picture);
// A layer to go right under another, for shapes that are drawn in its place: as
// large, and as one as faint and blended as that is.
std::unique_ptr<PhLayer> standInFor(const PhLayer &layer);
// The one there is under a layer whose own Shape is switched off, or null.
PhLayer *standInOf(const PhLayer &layer);
// Whether there is something closed in a picture, and lines.
struct Sorts {
  bool closed = false, open = false;
};
Sorts sortsOf(const PhLayer &picture);

// The layers whose shapes an object is: the one it is or is on, or else all
// that are drawn in it, in that order; pictures among them, but no mattes. Of
// one that others stand in for only those.
PH_EDITOR_API std::vector<PhLayer *> layersOf(PhObject &object);

// What a shape is made of to turn into something: itself and its holes, its
// other modifiers going on with whatever it is; or as asDrawn() where its Merge
// does more than holes.
PH_EDITOR_API std::vector<Piece> piecesOf(PhLayer &layer);
// What is seen of it, with what its modifiers make of it.
PH_EDITOR_API std::vector<Piece> asDrawn(PhLayer &layer);
// The same of all that an object is, and what the pictures in it are made of,
// for as long as the pieces are used.
struct Drawn {
  std::vector<Piece> pieces;
  std::vector<std::unique_ptr<PhLayer>> made;
};
PH_EDITOR_API Drawn asDrawnIn(PhObject &object);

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
