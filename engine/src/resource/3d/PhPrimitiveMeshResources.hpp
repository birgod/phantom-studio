#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "resource/3d/PhPrimitiveMesh3dResource.hpp"

// Concrete parametric primitives. Each exposes only its own shape parameters as
// reflected properties and builds geometry via PhPrimitiveMesh3d. The type is
// the shape (no shape enum), so adding a primitive is a new self-contained
// type. A PhMeshComponent3d references any of these as an ordinary
// PhMesh3dResource.

class PH_API PhBoxMesh3dResource : public PhPrimitiveMesh3dResource {
  PhVector3f _size{1.0f, 1.0f, 1.0f};

public:
  PhVector3f getSize() const;
  void setSize(const PhVector3f &size);

protected:
  std::shared_ptr<PhMesh3d> buildGeometry() const override;
};

class PH_API PhPlaneMesh3dResource : public PhPrimitiveMesh3dResource {
  PhVector2f _size{1.0f, 1.0f};

public:
  PhVector2f getSize() const;
  void setSize(const PhVector2f &size);

protected:
  std::shared_ptr<PhMesh3d> buildGeometry() const override;
};

class PH_API PhSphereMesh3dResource : public PhPrimitiveMesh3dResource {
  float _radius = 0.5f;
  int _segments = 32;
  int _rings = 16;

public:
  float getRadius() const;
  void setRadius(float radius);
  int getSegments() const;
  void setSegments(int segments);
  int getRings() const;
  void setRings(int rings);

protected:
  std::shared_ptr<PhMesh3d> buildGeometry() const override;
};

class PH_API PhCylinderMesh3dResource : public PhPrimitiveMesh3dResource {
  float _radius = 0.5f;
  float _height = 1.0f;
  int _segments = 32;

public:
  float getRadius() const;
  void setRadius(float radius);
  float getHeight() const;
  void setHeight(float height);
  int getSegments() const;
  void setSegments(int segments);

protected:
  std::shared_ptr<PhMesh3d> buildGeometry() const override;
};

class PH_API PhConeMesh3dResource : public PhPrimitiveMesh3dResource {
  float _radius = 0.5f;
  float _height = 1.0f;
  int _segments = 32;

public:
  float getRadius() const;
  void setRadius(float radius);
  float getHeight() const;
  void setHeight(float height);
  int getSegments() const;
  void setSegments(int segments);

protected:
  std::shared_ptr<PhMesh3d> buildGeometry() const override;
};

class PH_API PhTorusMesh3dResource : public PhPrimitiveMesh3dResource {
  float _radius = 0.5f;
  float _tubeRadius = 0.15f;
  int _segments = 32;
  int _rings = 16;

public:
  float getRadius() const;
  void setRadius(float radius);
  float getTubeRadius() const;
  void setTubeRadius(float tubeRadius);
  int getSegments() const;
  void setSegments(int segments);
  int getRings() const;
  void setRings(int rings);

protected:
  std::shared_ptr<PhMesh3d> buildGeometry() const override;
};

class PH_API PhCapsuleMesh3dResource : public PhPrimitiveMesh3dResource {
  float _radius = 0.5f;
  float _height = 1.0f;
  int _segments = 32;
  int _rings = 8;

public:
  float getRadius() const;
  void setRadius(float radius);
  float getHeight() const;
  void setHeight(float height);
  int getSegments() const;
  void setSegments(int segments);
  int getRings() const;
  void setRings(int rings);

protected:
  std::shared_ptr<PhMesh3d> buildGeometry() const override;
};

// Full per-axis extents (a box-fit); half-extents are size/2.
class PH_API PhEllipsoidMesh3dResource : public PhPrimitiveMesh3dResource {
  PhVector3f _size{1.0f, 1.0f, 1.0f};
  int _segments = 32;
  int _rings = 16;

public:
  PhVector3f getSize() const;
  void setSize(const PhVector3f &size);
  int getSegments() const;
  void setSegments(int segments);
  int getRings() const;
  void setRings(int rings);

protected:
  std::shared_ptr<PhMesh3d> buildGeometry() const override;
};
