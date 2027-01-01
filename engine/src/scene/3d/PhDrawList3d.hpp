#pragma once

#include "math/PhAABB.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/3d/PhPlacedMesh3d.hpp"

#include <cstdint>
#include <limits>
#include <memory>
#include <span>
#include <string_view>
#include <vector>

class PhComponent3d;
class PhMaterial3dResource;
class PhMeshComponent3d;
class PhNode;
class PhNode3d;
class PhScene3d;
class PhViewOccluders;
class PhViewSides;
enum class PhRender3dPass;

// All that takes part in a scene -- the enabled components of its active nodes,
// in document order -- with what every step and every picture asks of each. Of
// the thousands of meshes a scene can have that is kept, and looked at again
// where something told of a change (PhObjectChanges): asked anew they take
// longer than the GPU does to draw them. The others that draw are few, and the
// caller asks them itself; what draws nothing by its class (PhNode::answersTo)
// is left out of all that is for drawing.
//
// ⚠️ What a PhMeshRendererComponent3d or a PhMeshComponent3d does by its
// virtual functions is done here in its stead: an override in one of the two is
// not called for those that are known.
class PH_API PhDrawList3d {
public:
  PhDrawList3d();
  ~PhDrawList3d();

  struct Shown {
    PhComponent3d *component = nullptr;
    // It is not known whether it is what was wanted: to be asked itself.
    bool isAsked = false;
    // When it is not: what it says as something that blends (PhComponent3d).
    bool replacesWhatIsBehind = false;
    bool readsSceneDepth = false;
    bool readsSceneColor = false;
    int transparentOrder = 0;
    PhPlacedMesh3d mesh; // likewise
    float share = 0.0f;  // of the picture that it takes up, from solid()
  };
  struct Wanted {
    bool editor = false; // also what only the editor has
    uint32_t layers = 0xffffffffu;
    const PhViewSides *sides = nullptr;         // only what they may show
    const PhViewOccluders *occluders = nullptr; // but not what these hide
    // Where it is seen from: only what shows at that distance
    // (PhVisibleRangeComponent3d). All of it where that is null.
    const PhVector3f *eye = nullptr;
    // In a pass, those nearest to `eye` first, for they hide the others, after
    // those that are not known; else all in the order of the scene.
    bool nearestFirst = false;
  };
  // What draws in a pass; of the opaque one, only what scatters light when that
  // is asked for.
  std::vector<Shown> inPass(const PhScene3d &scene, PhRender3dPass pass,
                            const Wanted &wanted, bool onlyScattering = false);
  // Solid ones that hide what is behind them (PhMaterial3dResource::isSolid),
  // in the opaque pass: those that take up at least `share` of the picture
  // `viewProjection` makes, the largest first.
  std::vector<Shown> solid(const PhScene3d &scene, const Wanted &wanted,
                           const PhMatrix4f &viewProjection, float share);
  // What draws a depth, whether it casts a shadow or not.
  std::vector<Shown> inDepth(const PhScene3d &scene, const Wanted &wanted);

  struct Caster {
    PhComponent3d *component = nullptr;
    uint32_t layers = 0;
    // As of PhComponent3d; none of them when it is to be asked itself.
    bool isAsked = false;
    PhAABB bounds;
    uint64_t serial = 0; // PhObject::serial
    uint64_t signature = 0;
    uint32_t triangles = 0;
    PhPlacedMesh3d mesh;
  };
  // Those that one of `eyes` may see at its distance; all where there is none.
  std::vector<Caster> casters(const PhScene3d &scene, bool editor,
                              std::span<const PhVector3f> eyes = {});

  // Round the meshes that are known. `meshes` gets the others, and `asked`
  // those whose worldBounds() is to be counted in.
  PhAABB meshBounds(const PhScene3d &scene,
                    std::vector<const PhMeshComponent3d *> &meshes,
                    std::vector<const PhComponent3d *> &asked);

  // All that a ray may hit, or that is picked in another way: what is left out
  // are the meshes it goes past, and what draws them. `eye` as of Wanted. With
  // `onlyMeshes` none but those of the nodes that have a mesh it may hit.
  std::vector<PhComponent3d *> along(const PhScene3d &scene,
                                     const PhVector3f &origin,
                                     const PhVector3f &direction,
                                     const PhVector3f *eye = nullptr,
                                     bool onlyMeshes = false);

  // Things near a place, as of PhScene3d::nodesNear.
  struct Nearby {
    PhNode3d *node = nullptr;
    float distance = 0.0f;
  };
  struct Search {
    PhVector3f from = PhVector3f::Zero();
    float distance = std::numeric_limits<float>::infinity();
    std::string_view tag;
    const PhNode3d *except = nullptr;
    bool onlyNearest = false;
  };
  std::vector<Nearby> nearby(const PhScene3d &scene, const Search &search);

  // What may have a gizmo (PhComponent3d::renderGizmo). `eye` as of Wanted;
  // those on one of `always` whatever the distance.
  std::vector<PhComponent3d *> gizmos(const PhScene3d &scene,
                                      const PhVector3f *eye = nullptr,
                                      std::span<PhNode3d *const> always = {});
  // One that does something of its own as a step goes by, and what of it
  // (PhNode::answersTo).
  struct PH_API Step {
    PhNode *object = nullptr;
    PhComponent3d *component = nullptr; // null for a node
    bool peelsPose = false;
    bool updatesContent = false; // and is loaded, so its content is kept up
    bool mayBeLive = false;      // likewise
    bool isLate = false;

    static Step of(PhNode3d &node, bool hasContent);
    static Step of(PhComponent3d &component, bool hasContent);
    bool isAny() const {
      return peelsPose || updatesContent || mayBeLive || isLate;
    }
  };
  // In the order of the scene.
  std::shared_ptr<const std::vector<Step>> steps(const PhScene3d &scene);
  // Another number once a node that is shown has moved.
  uint64_t moves(const PhScene3d &scene);
  // What the meshes that are known are drawn with, each once.
  std::vector<std::shared_ptr<PhMaterial3dResource>>
  materials(const PhScene3d &scene);

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};