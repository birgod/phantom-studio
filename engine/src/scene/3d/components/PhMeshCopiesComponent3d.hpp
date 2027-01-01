#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhMeshCopySettings.hpp"
#include "render/PhMeshPlacements.hpp"
#include "scene/3d/PhComponent3d.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <vector>

class PhCopyPlaces3dResource;
class PhCopyPoses;
class PhMaterial3dResource;
class PhMesh3dResource;
class PhNode3d;
class PhSurfaceMaterial3dResource;
struct PhPosedClip;

// Whether the copies each play animation, and why not.
enum class PhCopyPosing : uint8_t {
  None,         // nothing beside them has them do so (PhCopyPoser3d)
  NoModel,      // they are of a mesh rather than of models
  NoClips,      // the models have none
  NothingMoves, // the clips move nothing there is in the models
  Failed,       // the GPU would not, or they are too many
  Posed,
};

// One mesh, or several, many times over, drawn at once: in a grid, a circle or
// a line, along a spline (PhSplineComponent3d), all over what another node
// shows or inside of it, or as data from outside says (PhPlaceCopiesNode). Or
// the pieces of what a node shows, as the letters of a text
// (PhTextComponent3d), each once. Each can be moved, turned, sized, coloured
// and hidden by that data in any of the layouts, and by the effectors near it
// (PhCopyEffectorComponent3d).
class PH_API PhMeshCopiesComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMeshCopiesComponent3d();
  ~PhMeshCopiesComponent3d() override;

  PhMeshCopiesComponent3d(const PhMeshCopiesComponent3d &) = delete;
  PhMeshCopiesComponent3d &operator=(const PhMeshCopiesComponent3d &) = delete;

  // With none, what the Mesh component beside this one draws is copied.
  PhRef<PhMesh3dResource> mesh() const;
  void setMesh(PhRef<PhMesh3dResource> mesh);
  // By the mesh's slots; a slot without one is drawn with the first, and all of
  // them in plain white when there is none.
  std::vector<std::shared_ptr<PhSurfaceMaterial3dResource>> materials() const;
  void setMaterials(
      std::vector<std::shared_ptr<PhSurfaceMaterial3dResource>> materials);

  // Several to copy in place of that: each child of this node with a mesh in or
  // under it is one, all its meshes together, in the materials its own
  // renderers have. A child that is switched off is left out; the node itself
  // may be, not to be seen where it is. With no such child, its own mesh.
  PhRef<PhNode3d> shapes() const;
  void setShapes(PhRef<PhNode3d> shapes);

  const PhMeshCopySettings &settings() const;
  template <typename T>
  void change(T PhMeshCopySettings::*member, const T &value,
              const char *property) {
    if (settings().*member == value)
      return;
    settingsToChange().*member = value;
    notifyPropertyChanged(property);
  }

  // What the Surface, Points, Spline and Particles layouts stand on, and the
  // Volume one fills; the Pieces are of what is there, and with no source of
  // what is beside this. Particles later in the scene than this are those of
  // the frame before.
  PhRef<PhNode3d> source() const;
  void setSource(PhRef<PhNode3d> source);
  bool sourceColor() const;
  void setSourceColor(bool take);

  // The groups of the effectors that work on them
  // (PhCopyEffectorComponent3d::group), a bit each.
  uint32_t effectorMask() const;
  void setEffectorMask(uint32_t mask);

  bool castShadows() const;
  void setCastShadows(bool cast);

  // Where those of the Given layout stand while no data says: as a model's file
  // scatters them.
  PhRef<PhCopyPlaces3dResource> placement() const;
  void setPlacement(PhRef<PhCopyPlaces3dResource> placement);

  // What each has of its own, until the scene stops; null for nothing. On the
  // scene's thread.
  void setData(std::shared_ptr<const PhMeshCopyData> data);
  std::shared_ptr<const PhMeshCopyData> data() const;

  // Where they stand in the world as things are now, worked out here: before
  // effectors, and before physics has moved them.
  struct Places {
    // Not for those on a surface or on points, which only the GPU knows.
    bool areKnown = false;
    std::vector<PhMeshCopy> copies;
    // Which each is of copiedShapes(); empty where all are the first.
    std::vector<uint32_t> shapes;
    uint64_t version = 0; // another whenever they are others
  };
  const Places &places() const;
  // What is copied: each of them a mesh or several, and what takes each into
  // the copy. Empty for nothing.
  struct Part {
    std::shared_ptr<PhMesh3dResource> mesh;
    PhMatrix4f own = PhMatrix4f::Identity();
    // By its slots; a slot without one is drawn with the first.
    std::vector<std::shared_ptr<PhMaterial3dResource>> materials;
  };
  std::vector<std::vector<Part>> copiedShapes() const;

  // How many are drawn.
  int copyCount() const;
  // What a component beside this has made of them that has each play
  // animation, and the clips it was given, of the first model with any.
  PhCopyPosing posing() const;
  std::vector<PhPosedClip> posedClips() const;
  PhDiagnostic status() const;
  // Those drawn, in the world, by their number; of a shape of several meshes
  // where the first is. ⚠️ Waits for the GPU: for tests and diagnosis.
  std::vector<PhMeshCopy> readCopies() const;

  // All that is drawn, one call for each mesh: where the copies of it are, and
  // with what by its slots. Good during the call.
  struct DrawnPart {
    const PhMesh3dResource &mesh;
    PhMeshPlacements placements;
    std::function<const PhMaterial3dResource *(uint32_t slot)> materialAt;
    // How each bends by itself; null where none does.
    const PhCopyPoses *poses = nullptr;
  };
  void eachDrawn(const std::function<void(const DrawnPart &)> &use) const;

  bool hasLiveContent() const override;
  void onUpdateContent() override;
  void lateUpdateContent() override;
  bool drawsInPass(PhRender3dPass pass) const override;
  int transparentOrder() const override;
  bool readsSceneDepth() const override;
  bool readsSceneColor() const override;
  bool replacesWhatIsBehind() const override;
  bool scattersLight() const override;
  void prepareView3d(const PhRender3dContext &context) override;
  void render3d(const PhRender3dContext &context) override;
  uint64_t depthSignature() const override;
  void renderDepth3d(const PhDepthRender3dContext &context) override;
  bool isMarkedSeenThrough() const override { return true; }
  bool takeMotion3d(PhGpuCommandBuffer &commandBuffer, double time,
                    double previousTime) override;
  void renderMotion3d(PhGpuCommandBuffer &commandBuffer,
                      const PhMotionView &view) override;
  PhAABB worldBounds() const override;
  std::optional<PhAABB> extent() const override;
  void renderGizmo(const PhEditorDrawContext &context) override;
  float pick(const PhPickContext &context) const override;
  // The nearest copy the ray meets, and which it is.
  PhTouch3d touch(const PhPictureRay3d &ray) const override;
  bool pickRect(const PhRectPickContext &context) const override;

protected:
  void onStop() override;

private:
  PhMeshCopySettings &settingsToChange();
};
