#pragma once

#include "PhAlembicFrame.hpp"
#include "PhAlembicShape.hpp"
#include "PhAlembicStreams.hpp"

#include <map>
#include <memory>
#include <string>
#include <vector>

#include <Alembic/AbcGeom/ICamera.h>
#include <Alembic/AbcGeom/IXform.h>

// How a file that does not say is to be read, in place of what is usual.
struct PhAlembicReadOptions {
  bool isZUp = false;
  double metersPerUnit = 0.0; // 0: as the program that wrote it has it
  bool operator==(const PhAlembicReadOptions &) const = default;
};

// An open file, and what is in it. For several threads at once. Alembic's
// exceptions come through.
class PhAlembicArchive {
public:
  PhAlembicArchive(const std::string &filepath,
                   const PhAlembicReadOptions &options);

  void decode(Ph3dDecodeResult &out) const;
  // By the key decode() gave the primitive; false when there is none such.
  bool moment(const std::string &key, size_t index,
              Ph3dDecodeMoment &out) const;

private:
  struct Node {
    std::string name;
    int parent = -1;
    Alembic::AbcGeom::IXform xform; // may be none
    std::vector<int> shapes;
    int camera = -1;
  };
  struct Camera {
    std::string key;
    Alembic::AbcGeom::ICamera camera;
  };
  struct Shape {
    std::unique_ptr<PhAlembicShape> shape;
    std::vector<std::string> keys; // of its parts
  };

  void open(const Alembic::Abc::IObject &object, int parent);
  void put(const Alembic::Abc::IObject &object, int node);
  std::string keyOf(std::string path);

  std::string _filepath;
  PhAlembicFrame _frame;
  PhAlembicStreams _streams; // what all below reads from
  Alembic::Abc::IArchive _archive;
  std::vector<Node> _nodes; // a parent before its children
  std::vector<Shape> _shapes;
  std::vector<Camera> _cameras;
  // By the path of the object, as an instance is the same one.
  std::map<std::string, int> _shapeOf;
  struct Part {
    int shape = 0;
    size_t part = 0;
  };
  std::map<std::string, Part> _partOf; // by key
  std::map<std::string, int> _leftOut; // by kind
};
