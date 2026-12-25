#pragma once

#include "core/PhVectorPath.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <span>

// Other paths made of a path: part of it, one with round corners, a larger one,
// a restless one. Curves stay curves unless it says otherwise. All lengths are
// those of the path's own places, and what is no number is passed over.
namespace PhPathEdits {

// What is between two places on its way, 0 to 1 of its length: of each of its
// outlines, or of all of them one after the other. `to` may be past 1, and then
// it goes on from the beginning, which is one piece where the outline is
// closed. All of it where they are 1 or more apart, and nothing where `to` is
// not after `from`.
PH_API PhVectorPath trimmed(const PhVectorPath &path, float from, float to,
                            bool each = true);

// Its corners as parts of a circle of that radius, as far as there is room. A
// curve has corners where it turns at once, and not along its way.
// `alongSides`: the radius is how far of each side is gone, and not that of the
// circle, as Lottie and After Effects have it. The same for a right angle.
PH_API PhVectorPath rounded(const PhVectorPath &path, float radius,
                            bool alongSides = false);

// What is inside of its outlines and `by` further out, or in where that is less
// than 0: lines instead of curves, off by the tolerance at most. Those that are
// not closed stay as they are.
PH_API PhVectorPath grown(const PhVectorPath &path, float by,
                          PhOutlines::Pen::Join join, float miterLimit,
                          float tolerance);

struct Restless {
  float amount = 0.0f;   // how far a point is off, at most
  float spacing = 50.0f; // from one of them to the next; corners stay some
  bool smooth = true;    // curves from one to the next, or lines
  int seed = 0;
  // Where in their way they are: another whole number is another place.
  double phase = 0.0;
};
PH_API PhVectorPath restless(const PhVectorPath &path, const Restless &how);

enum class Operation : uint8_t { Union, Subtract, Intersect, Exclude };
// The insides of them as one: what is in any of them, in the first and none of
// the others, in all, or in an odd number of them. Lines instead of curves, off
// by the tolerance at most.
PH_API PhVectorPath combined(std::span<const PhVectorPath> paths,
                             Operation operation, float tolerance);

PH_API void append(PhVectorPath &to, const PhVectorPath &path,
                   const PhVectorTransform &places);

// The way along the first of its outlines that has a length.
class PH_API Along {
public:
  Along() = default;
  explicit Along(const PhVectorPath &path);

  float length() const; // 0 where there is none
  bool isClosed() const;
  struct Place {
    PhVector2f at{0.0f, 0.0f};
    PhVector2f way{1.0f, 0.0f}; // where it goes there, 1 long
  };
  // So far from its beginning. Before that and past its end a closed one goes
  // around again, and any other straight on.
  Place at(float far) const;

private:
  struct Road;
  std::shared_ptr<const Road> _road;
};

} // namespace PhPathEdits
