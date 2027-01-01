#pragma once

#include "codec/3d/Ph3dCodec.hpp"
#include "PhAlembicFrame.hpp"

#include <cstddef>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <utility>
#include <vector>

#include <Alembic/Abc/IObject.h>

// A mesh or the curves of a file, at any time: in the engine's frame, and wound
// as its meshes are. For several threads at once. Alembic's exceptions come
// through.
//
// How the vertices lie on the points is found out once, and then a moment is
// only where they are; unless the faces, the colours or the UVs change too,
// when each moment is a mesh of its own.
class PhAlembicShape {
public:
  // Null for what is neither.
  static std::unique_ptr<PhAlembicShape> of(const Alembic::Abc::IObject &object,
                                            const PhAlembicFrame &frame);
  virtual ~PhAlembicShape() = default;

  const std::string &name() const { return _name; }
  // The names of the sets its faces are in, a part each, drawn by themselves;
  // an empty one for those in none.
  const std::vector<std::string> &parts() const { return _parts; }
  // The file's seconds it has a sample for, rising; empty when it stands still.
  const std::vector<double> &times() const { return _times; }

  Ph3dDecodeMesh mesh(size_t part) const;
  void moment(size_t part, size_t index, Ph3dDecodeMoment &out) const;
  // Lets go of how its vertices lie, until that is asked for again.
  void forget() const;

  // How the vertices of a part lie.
  struct Part {
    std::vector<uint32_t> points;  // each is at
    std::vector<uint32_t> normals; // the slot each faces as; empty for curves
    std::vector<PhVector2f> texCoords;
    std::vector<PhColor> colors;
    std::vector<uint32_t> indices;
  };
  struct Faces {
    std::vector<uint32_t> starts{0};
    std::vector<uint32_t> points; // by corner
    uint32_t count() const { return static_cast<uint32_t>(starts.size() - 1); }
  };
  struct Layout {
    std::vector<Part> parts;
    // Where the file has no normals: the slot each corner's are added up in,
    // and what they are worked out of.
    std::vector<uint32_t> cornerSlots;
    size_t slotCount = 0;
    Faces faces;
    size_t pointCount = 0;
  };
  struct Places {
    std::vector<PhVector3f> points;
    std::vector<PhVector3f> normals; // by slot
  };

protected:
  explicit PhAlembicShape(std::string name) : _name(std::move(name)) {}

  virtual Ph3dDecodeTopology topology() const = 0;
  // The normals of these moments say which corners share a vertex.
  virtual Layout layoutAt(const std::vector<double> &times) const = 0;
  virtual Places placesAt(double time, const Layout &layout) const = 0;

  std::string _name;
  std::vector<std::string> _parts{std::string()};
  std::vector<double> _times;
  bool _isWhole = false; // each moment is a mesh of its own

private:
  std::shared_ptr<const Layout> layout() const;
  Ph3dDecodeMesh meshOf(size_t part, const Layout &layout,
                        const Places &places) const;

  mutable std::mutex _mutex;
  mutable std::shared_ptr<const Layout> _layout;
};
