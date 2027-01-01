#pragma once

#include "core/PhColor.hpp"
#include "core/PhMesh3d.hpp"
#include "core/PhUvPlacement.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "render/PhEnvironmentMap.hpp"
#include "render/PhFurMaterial3d.hpp"
#include "render/PhLighting3d.hpp"
#include "render/PhVolumeDraw.hpp"
#include "resource/texture/PhTextureResource.hpp"

#include <array>
#include <cstdint>
#include <map>
#include <memory>
#include <string>
#include <vector>

// A 3D scene as it is at one moment and as one camera sees it, all of it in
// memory: what a renderer that is not the engine's own works from
// (PhShotRenderer). phTakeSceneShot makes one.
//
// In the world, in metres, with the engine's axes: x to the right, y up and z
// ahead (left-handed), triangles clockwise from in front. Colours are linear
// light on BT.709 primaries, 1.0 the white of a surface fully lit, unless it
// says that they are for a display.
struct PhSceneShot {
  // Four of a pixel, rows from the top: halves of linear light, or bytes as a
  // display is given them (or as the numbers they are, in a map of those).
  struct Picture {
    int width = 0;
    int height = 0;
    bool isLight = false;
    std::vector<uint8_t> pixels;
  };
  struct Map {
    std::shared_ptr<const Picture> picture; // null for none
    PhUvPlacement lies;
    PhTextureWrap wrapU = PhTextureWrap::Repeat;
    PhTextureWrap wrapV = PhTextureWrap::Repeat;
    explicit operator bool() const { return picture != nullptr; }
  };

  // By the names and with the meaning that OpenPBR has (PhPbrMaterial3d-
  // Resource), each colour and number times its map.
  struct Surface {
    enum class Kind {
      Lit,
      Glowing,       // emission alone: it is as bright as that, lit or not
      Holdout,       // it cuts a hole into the picture
      ShadowCatcher, // only the shadows that fall on it are seen
    };
    Kind kind = Kind::Lit;
    std::string name;
    PhColor baseColor{0.8f, 0.8f, 0.8f, 1.0f}; // a: its opacity
    float baseDiffuseRoughness = 0.0f;
    float metalness = 0.0f;
    float specularWeight = 1.0f;
    PhColor specularColor{1.0f, 1.0f, 1.0f, 1.0f};
    float specularRoughness = 0.3f;
    float specularIor = 1.5f;
    float anisotropy = 0.0f;
    float tangentRotation = 0.0f; // degrees
    float coatWeight = 0.0f;
    PhColor coatColor{1.0f, 1.0f, 1.0f, 1.0f};
    float coatRoughness = 0.0f;
    float coatIor = 1.6f;
    float fuzzWeight = 0.0f;
    PhColor fuzzColor{1.0f, 1.0f, 1.0f, 1.0f};
    float fuzzRoughness = 0.5f;
    float transmissionWeight = 0.0f;
    PhColor transmissionColor{1.0f, 1.0f, 1.0f, 1.0f};
    float transmissionDepth = 0.0f; // metres; 0: whatever way it goes
    // It is the face of water: what goes in gets less by the metre, as the
    // depth says, and comes to this colour where it is deep.
    bool isWater = false;
    PhColor waterColor{0.0f, 0.0f, 0.0f, 1.0f};
    // How steep its waves make it, for the mesh is too coarse to have the small
    // ones: the sum of these, each by the metre along the mesh's x in red and
    // along its z in green, all of them. Light in name alone.
    std::vector<Map> slopes;
    bool isThin = false;
    float subsurfaceWeight = 0.0f;
    PhColor subsurfaceColor{0.8f, 0.8f, 0.8f, 1.0f};
    PhVector3f subsurfaceRadius{0.0f, 0.0f, 0.0f}; // metres, of each colour
    float subsurfaceAnisotropy = 0.0f;
    float thinFilmThickness = 0.0f; // micrometres; 0 for none
    float thinFilmIor = 1.4f;
    PhColor emission{0.0f, 0.0f, 0.0f, 1.0f};
    // Its opacity counts (blended), or what is below the cutoff is not there.
    bool isBlended = false;
    float alphaCutoff = 0.0f;
    bool addsLight = false; // to what is behind, which it does not hide
    bool isDoubleSided = true;

    std::array<Map, kPhPbrMaps> maps; // by PhPbrMap
    const Map &map(PhPbrMap which) const {
      return maps[static_cast<size_t>(which)];
    }
    Map &map(PhPbrMap which) { return maps[static_cast<size_t>(which)]; }
  };

  // One of a mesh, or of all that is copied of it.
  struct Place {
    PhMatrix4f toWorld = PhMatrix4f::Identity();
    PhColor color{1.0f, 1.0f, 1.0f, 1.0f}; // times the surface's
  };
  struct Thing {
    std::string name; // of its node
    // The same one from shot to shot for as long as it is the same.
    std::shared_ptr<const PhMesh3d> mesh;
    std::vector<int>
        surfaces; // by the mesh's slots; into PhSceneShot::surfaces
    std::vector<Place> places;
    bool isSeen = true; // by the camera; else only in mirrors and as shadow
    bool castsShadows = true;
  };

  // Fur, hair or grass.
  struct Strands {
    std::string name;
    uint32_t pointsOfEach = 0;
    // One strand after the other. w: how wide it is there, in metres.
    std::vector<PhVector4f> points;
    // Of each strand: what its look's colours are multiplied with.
    std::vector<PhVector3f> colors;
    PhFurMaterial3d::Look look;
    bool isSeen = true;
    bool castsShadows = true;
  };

  // Smoke in a box round its middle: x first, then y.
  struct Smoke {
    std::string name;
    std::array<uint32_t, 3> cells{};
    // Its colour times how much there is, and how much there is.
    std::vector<std::array<float, 4>> smoke;
    // How warm it is, for a flame; empty for none.
    std::vector<float> heat;
    PhMatrix4f toWorld = PhMatrix4f::Identity(); // of the box's frame
    PhVector3f size{1.0f, 1.0f, 1.0f};           // in that frame
    PhVolumeLook look;
    bool isSeen = true;
    bool castsShadows = true;
  };

  struct Light {
    std::string name;
    // Its intensity as this camera takes it in, in no unit.
    PhLightRenderData light;
    Map picture; // that a surface light shows; for a display
    bool castsShadows = true;
  };

  // What is round it all.
  struct Sky {
    Map picture; // none: `color` alone
    PhEnvironmentLayout layout = PhEnvironmentLayout::Equirectangular;
    PhColor color{0.0f, 0.0f, 0.0f, 1.0f}; // times the picture
    float turned = 0.0f;                   // radians, about the way up
    float lights = 1.0f; // how much more of it lights than is seen
    bool isSeen = false; // behind all; else the picture is see-through there
  };

  struct Camera {
    PhVector3f position{0.0f, 0.0f, 0.0f};
    PhVector3f right{1.0f, 0.0f, 0.0f};
    PhVector3f up{0.0f, 1.0f, 0.0f};
    PhVector3f ahead{0.0f, 0.0f, 1.0f};
    bool isOrthographic = false;
    // What the picture shows, a metre ahead; or of an orthographic one, at any
    // distance.
    float left = -1.0f, rightSide = 1.0f, bottom = -1.0f, top = 1.0f;
    float nearest = 0.01f, farthest = 1000.0f;
    // Of its lens, in metres: how wide open it is from its middle, and what is
    // sharp. 0 for all of it.
    float apertureRadius = 0.0f;
    float focus = 1.0f;
    float bokehAspect = 1.0f;
  };

  int width = 0;
  int height = 0;
  Camera camera;
  std::vector<Surface> surfaces;
  std::vector<Thing> things;
  std::vector<Strands> strands;
  std::vector<Smoke> smokes;
  std::vector<Light> lights;
  Sky sky;
  // What the scene shows that is not in it, and how many of each.
  std::map<std::string, int> leftOut;
};
