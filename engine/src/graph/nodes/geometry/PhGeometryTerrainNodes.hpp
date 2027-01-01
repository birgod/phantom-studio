#pragma once

#include "graph/nodes/geometry/PhGeometryNodes.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhTerrain.hpp"

#include <algorithm>
#include <optional>
#include <utility>
#include <vector>

class PhTextureResource;

// Ground to start from: flat, or as high as a picture is bright.
class PH_API PhGeometryTerrainNode : public PhGeometryNode {
public:
  static constexpr int MostCells = 2048;

  PhGeometryTerrainNode();
  ~PhGeometryTerrainNode() override;
  const PhVector2f &size() const { return _size; }
  void setSize(const PhVector2f &metres);
  int cells() const { return _cells; }
  void setCells(int count) {
    change(_cells, std::clamp(count, 2, MostCells), "cells");
  }
  PhRef<PhTextureResource> picture() const;
  void setPicture(PhRef<PhTextureResource> picture);
  bool hasPicture() const;
  float height() const { return _height; }
  void setHeight(float metres) { change(_height, metres, "height"); }
  float middle() const { return _middle; }
  void setMiddle(float level) { change(_middle, level, "middle"); }

  Geometry make(PhGeometryMaking &making) const override;
  std::vector<PhRef<PhResource>> resources() const override;

private:
  PhVector2f _size{200.0f, 200.0f};
  int _cells = 256;
  PhRef<PhTextureResource> _picture;
  float _height = 50.0f;
  float _middle = 0.0f;
};

// One that does something to ground, as much of it as a formula says for each
// point.
class PH_API PhGeometryGroundNode : public PhGeometryWhereNode {
public:
  Geometry make(PhGeometryMaking &making) const override;

protected:
  using PhGeometryWhereNode::PhGeometryWhereNode;
  // False with an error reported when it cannot be done.
  virtual bool shape(PhTerrain::Ground &ground, const std::vector<float> &much,
                     PhGeometryMaking &making) const = 0;
  // What it says of each point besides, given the ground there was.
  virtual void tell(PhGeometry & /*made*/, const PhTerrain::Ground & /*was*/,
                    const PhTerrain::Ground & /*is*/) const {}
};

class PH_API PhGeometryTerrainNoiseNode : public PhGeometryGroundNode {
public:
  using Noise = PhTerrain::Noise;
  PhGeometryTerrainNoiseNode();
  const Noise &noise() const { return _noise; }
  template <typename V>
  void set(V Noise::*member, V value, const char *property) {
    change(_noise.*member, std::move(value), property);
  }

protected:
  bool shape(PhTerrain::Ground &ground, const std::vector<float> &much,
             PhGeometryMaking &making) const override;

private:
  Noise _noise;
};

class PH_API PhGeometryTerracesNode : public PhGeometryGroundNode {
public:
  using Terraces = PhTerrain::Terraces;
  PhGeometryTerracesNode();
  const Terraces &terraces() const { return _terraces; }
  template <typename V>
  void set(V Terraces::*member, V value, const char *property) {
    change(_terraces.*member, std::move(value), property);
  }

protected:
  bool shape(PhTerrain::Ground &ground, const std::vector<float> &much,
             PhGeometryMaking &making) const override;

private:
  Terraces _terraces;
};

// Ground as high as another shape is there.
class PH_API PhGeometryFitTerrainNode : public PhGeometryGroundNode {
public:
  using Fitting = PhTerrain::Fitting;
  PhGeometryFitTerrainNode();
  const Fitting &fitting() const { return _fitting; }
  template <typename V>
  void set(V Fitting::*member, V value, const char *property) {
    change(_fitting.*member, std::move(value), property);
  }

protected:
  bool shape(PhTerrain::Ground &ground, const std::vector<float> &much,
             PhGeometryMaking &making) const override;

private:
  Fitting _fitting;
};

// Rain on it. Each point has a value "worn" and one "settled": how much, in
// metres, was taken from there and was left.
class PH_API PhGeometryErodeNode : public PhGeometryGroundNode {
public:
  using Rain = PhTerrain::Rain;
  PhGeometryErodeNode();
  const Rain &rain() const { return _rain; }
  template <typename V>
  void set(V Rain::*member, V value, const char *property) {
    change(_rain.*member, std::move(value), property);
  }

protected:
  bool shape(PhTerrain::Ground &ground, const std::vector<float> &much,
             PhGeometryMaking &making) const override;
  void tell(PhGeometry &made, const PhTerrain::Ground &was,
            const PhTerrain::Ground &is) const override;

private:
  Rain _rain;
};

class PH_API PhGeometrySlumpNode : public PhGeometryGroundNode {
public:
  using Slump = PhTerrain::Slump;
  PhGeometrySlumpNode();
  const Slump &slump() const { return _slump; }
  template <typename V>
  void set(V Slump::*member, V value, const char *property) {
    change(_slump.*member, std::move(value), property);
  }

protected:
  bool shape(PhTerrain::Ground &ground, const std::vector<float> &much,
             PhGeometryMaking &making) const override;
  void tell(PhGeometry &made, const PhTerrain::Ground &was,
            const PhTerrain::Ground &is) const override;

private:
  Slump _slump;
};

// What ground is like, as values of its points to go by in what follows.
class PH_API PhGeometryTerrainValuesNode : public PhGeometryNode {
public:
  PhGeometryTerrainValuesNode();
  float reach() const { return _reach; }
  void setReach(float metres) {
    change(_reach, std::max(metres, 0.0f), "reach");
  }
  Geometry make(PhGeometryMaking &making) const override;

private:
  float _reach = 5.0f;
};
