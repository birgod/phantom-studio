#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <span>
#include <vector>

// Shapes on a plane by the lines around them: letters, drawings. What takes
// them apart, puts them together and asks what is inside.
namespace PhOutlines {

// Closed, without its first point again at the end.
using Outline = std::vector<PhVector2f>;

// What counts as inside where outlines go round a place more than once: all
// but what they go round as often one way as the other, or every other time.
enum class Rule { NonZero, EvenOdd };

// The outlines of what they enclose together: none crosses itself or another,
// and each has the inside on its left, where X is to the right and Y up. Points
// that are no numbers are passed over.
PH_API std::vector<Outline> enclosed(std::span<const Outline> outlines,
                                     Rule rule = Rule::NonZero);
// The outlines of what is inside of both; each as enclosed() gives them.
PH_API std::vector<Outline> common(std::span<const Outline> one,
                                   std::span<const Outline> other);
// Those of what is inside of `one` and not of `other`, both of which are as
// enclosed() gives them.
PH_API std::vector<Outline> without(std::span<const Outline> one,
                                    std::span<const Outline> other);

struct PH_API Triangles {
  std::vector<PhVector2f> points;
  std::vector<uint32_t> indices; // three each, going round to the left
};
// All that they enclose (by the non-zero rule) in triangles of which none lies
// on both sides of one of the outlines, and that share their points wherever
// they meet. `even` makes them less thin, and is for outlines that do not cross
// or lie in one another but as holes: it does not keep to the lines otherwise.
PH_API Triangles triangles(std::span<const Outline> outlines, bool even);

// Whether places are inside of outlines as enclosed() gives them.
class PH_API Inside {
public:
  explicit Inside(std::span<const Outline> outlines);
  bool contains(const PhVector2f &place) const;
  const PhVector2f &least() const { return _least; }
  const PhVector2f &most() const { return _most; }

private:
  struct Side {
    PhVector2f from, to;
  };
  PhVector2f _least{0.0f, 0.0f}, _most{0.0f, 0.0f};
  // The sides by the strips of its height they are in.
  std::vector<std::vector<Side>> _strips;
};

// How a line is drawn.
struct PH_API Pen {
  enum class Join : uint8_t { Miter, Round, Bevel };
  enum class Cap : uint8_t { Butt, Round, Square };
  float width = 1.0f;
  Join join = Join::Miter;
  Cap cap = Cap::Butt;
  float miterLimit = 4.0f; // in widths; sharper corners are bevelled
  // How far a round one may be off.
  float tolerance = 0.01f;
};
// What the pen covers along the line, as enclosed() gives it.
PH_API std::vector<Outline> stroke(std::span<const PhVector2f> line,
                                   bool closed, const Pen &pen);
// The same in fewer steps, for triangles(): outlines that enclose it together
// and may go round a place more than once, but never the other way.
PH_API std::vector<Outline> around(std::span<const PhVector2f> line,
                                   bool closed, const Pen &pen);
// What outlines as enclosed() gives them enclose, `by` further out everywhere,
// or in where that is less than 0. The pen says how corners are there; its
// width does not count.
PH_API std::vector<Outline> grown(std::span<const Outline> outlines, float by,
                                  const Pen &pen);
// The line in pieces: as long as each number says, drawn and left out in turn,
// from `offset` into them on.
PH_API std::vector<Outline> dashed(std::span<const PhVector2f> line,
                                   bool closed, std::span<const float> lengths,
                                   float offset);

} // namespace PhOutlines
