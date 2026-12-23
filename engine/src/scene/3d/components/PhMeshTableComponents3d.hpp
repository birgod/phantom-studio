#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/components/PhMeshModifierComponents3d.hpp"

#include <cstdint>
#include <memory>

class PhTableResource;

// Between a mesh and the numbers of a Table (PhMeshRows). The columns have the
// same names both ways: x, y and z in metres, in the node's own directions, nx,
// ny and nz the way it faces, u and v, and r, g, b and a from 0 to 1; and for
// faces a, b and c, the rows their corners are, and d for one of four.

enum class PhTableMeshJoin {
  Triangles, // every three rows
  Grid,
  Line,
};

// A mesh out of a table that a graph, a script or a sound writes, anew whenever
// something in it changes.
class PH_API PhTableMeshComponent3d : public PhMeshModifierComponent3d {
public:
  PhTableMeshComponent3d();
  ~PhTableMeshComponent3d() override;

  PhRef<PhTableResource> points() const;
  void setPoints(PhRef<PhTableResource> table);
  // With one, `join` says nothing.
  PhRef<PhTableResource> faces() const;
  void setFaces(PhRef<PhTableResource> table);
  PhTableMeshJoin join() const { return _join; }
  void setJoin(PhTableMeshJoin join);
  // Rows of the table to a row of the grid.
  int across() const { return _across; }
  void setAcross(int points);
  bool closesAcross() const { return _closesAcross; }
  void setClosesAcross(bool close) {
    change(_closesAcross, close, "closeAcross");
  }
  bool closesDown() const { return _closesDown; }
  void setClosesDown(bool close) { change(_closesDown, close, "closeDown"); }
  bool isGrid() const { return _join == PhTableMeshJoin::Grid; }
  bool canClose() const { return _join != PhTableMeshJoin::Triangles; }
  float crease() const { return _crease; }
  void setCrease(float degrees);
  bool flips() const { return _flips; }
  void setFlips(bool flip) { change(_flips, flip, "flip"); }

  bool hasLiveContent() const override;

protected:
  Mesh modify(const Mesh &mesh) override;
  bool lookAround() override;
  bool needsMesh() const override { return false; }

private:
  PhRef<PhTableResource> _points;
  PhRef<PhTableResource> _faces;
  PhTableMeshJoin _join = PhTableMeshJoin::Grid;
  int _across = 10;
  bool _closesAcross = false;
  bool _closesDown = false;
  float _crease = 60.0f;
  bool _flips = false;
  bool _chosen = false; // another table, not read yet
  uint64_t _seenPoints = 0;
  uint64_t _seenFaces = 0;
};

// The mesh as it is after the ones before this into a table, for a graph or a
// script to read: over whatever is in there, whenever the mesh is another or
// the table was reset. What is written to it in between stays, so a graph can
// move the points for a Table Mesh elsewhere to draw. The mesh goes on as it
// came.
class PH_API PhMeshToTableComponent3d : public PhMeshModifierComponent3d {
public:
  PhMeshToTableComponent3d();
  ~PhMeshToTableComponent3d() override;

  PhRef<PhTableResource> points() const;
  void setPoints(PhRef<PhTableResource> table);
  PhRef<PhTableResource> faces() const;
  void setFaces(PhRef<PhTableResource> table);
  bool onePerPlace() const { return _onePerPlace; }
  void setOnePerPlace(bool one) { change(_onePerPlace, one, "onePerPlace"); }
  bool details() const { return _details; }
  void setDetails(bool details) { change(_details, details, "details"); }

protected:
  Mesh modify(const Mesh &mesh) override;
  bool lookAround() override;

private:
  PhRef<PhTableResource> _points;
  PhRef<PhTableResource> _faces;
  bool _onePerPlace = true;
  bool _details = true;
  bool _chosen = false; // another table, not written yet
};
