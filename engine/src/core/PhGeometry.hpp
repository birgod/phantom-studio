#pragma once

#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <span>
#include <string>
#include <string_view>
#include <variant>
#include <vector>

class PhMesh3d;

// What a shape that is made step by step consists of, each with values of its
// own.
enum class PhGeometryPart : uint8_t {
  Points,
  Corners, // of faces: what differs from one face to the next at a point
  Faces,   // and lines
  Copies,
};

// Values by name, one for each of a part: "color", "speed". The names that mean
// something, and what they are:
//
//   normal (3)    the way a point or a corner faces
//   color (4)     linear, with its opacity
//   uv (2)        where on a picture
//   size (1, 3)   how large what is put on a point is
//   rotation (3)  how it is turned, in degrees, as a node's is
//   velocity (3)  metres a second
//   material (1)  the slot a face has
//
// The place of a point is no column (PhGeometry::positions).
struct PH_API PhGeometryColumn {
  using Values =
      std::variant<std::vector<float>, std::vector<int32_t>,
                   std::vector<PhVector2f>, std::vector<PhVector3f>,
                   std::vector<PhVector4f>, std::vector<std::string>>;

  std::string name;
  std::shared_ptr<const Values> values;

  size_t count() const;
  size_t bytes() const;
  // How many numbers one of them is; 0 for text.
  int width() const;
  // Those, the ones there are none of 0.
  void read(size_t index, float (&numbers)[4]) const;
};

// Points, faces with any number of corners, lines, and copies of other shapes:
// what goes from node to node in a geometry graph. Made and then shared, never
// changed: another one is a copy with other values, which shares all that is
// the same.
//
// Lengths are metres, Y up and Z forward. A face goes round clockwise as seen
// from where it faces, as a mesh's triangles do.
class PH_API PhGeometry {
public:
  using Ref = std::shared_ptr<const PhGeometry>;
  using Part = PhGeometryPart;
  using Values = PhGeometryColumn::Values;

  enum class FaceKind : uint8_t {
    Polygon,
    Line, // from its first corner to its last
    Loop, // and back to the first
  };
  // Another shape, put somewhere: only written out where it has to be.
  struct Copy {
    uint32_t shape = 0; // of shapes()
    PhMatrix4f place = PhMatrix4f::Identity();
  };

  PhGeometry();

  size_t count(Part part) const;
  size_t pointCount() const { return _positions->size(); }
  size_t cornerCount() const { return _corners->size(); }
  size_t faceCount() const { return _starts->size() - 1; }
  size_t copyCount() const { return _copies->size(); }
  bool isEmpty() const { return pointCount() == 0 && copyCount() == 0; }

  std::span<const PhVector3f> positions() const { return *_positions; }
  // The point each corner is at.
  std::span<const uint32_t> corners() const { return *_corners; }
  // Those of one face.
  std::span<const uint32_t> cornersOf(size_t face) const {
    return corners().subspan((*_starts)[face],
                             (*_starts)[face + 1] - (*_starts)[face]);
  }
  // Which corner a face starts with; one more than there are faces.
  std::span<const uint32_t> starts() const { return *_starts; }
  FaceKind faceKind(size_t face) const {
    return _kinds->empty() ? FaceKind::Polygon : (*_kinds)[face];
  }
  std::span<const FaceKind> faceKinds() const { return *_kinds; }
  bool hasLines() const { return !_kinds->empty(); }

  std::span<const Copy> copies() const { return *_copies; }
  std::span<const Ref> shapes() const { return *_shapes; }

  const std::vector<PhGeometryColumn> &columns(Part part) const {
    return _columns[static_cast<size_t>(part)];
  }
  const PhGeometryColumn *column(Part part, std::string_view name) const;
  // Its values, when it has that type; null otherwise.
  template <typename T>
  const std::vector<T> *find(Part part, std::string_view name) const {
    const PhGeometryColumn *found = column(part, name);
    return found ? std::get_if<std::vector<T>>(found->values.get()) : nullptr;
  }

  // For whoever makes one, before it is shared. ⚠️ Whatever changes how many
  // there are of a part takes that part's columns with it.
  void setPositions(std::vector<PhVector3f> positions);
  // `starts` as starts() has it. `kinds` for each face, or none when all are
  // polygons.
  void setFaces(std::vector<uint32_t> corners, std::vector<uint32_t> starts,
                std::vector<FaceKind> kinds = {});
  void setCopies(std::vector<Copy> copies, std::vector<Ref> shapes);
  // False, and nothing done, when there are not as many as of the part.
  bool setColumn(Part part, std::string_view name, Values values);
  bool setColumn(Part part, PhGeometryColumn column);
  void removeColumn(Part part, std::string_view name);

  // How much memory it takes, with what it shares; its shapes too.
  size_t bytes() const;
  // Whether it is the other in all that it holds.
  bool isSameAs(const PhGeometry &other) const;

private:
  template <typename T> using Shared = std::shared_ptr<const std::vector<T>>;

  Shared<PhVector3f> _positions;
  Shared<uint32_t> _corners;
  Shared<uint32_t> _starts;
  Shared<FaceKind> _kinds;
  Shared<Copy> _copies;
  Shared<Ref> _shapes;
  std::vector<PhGeometryColumn> _columns[4];
};
