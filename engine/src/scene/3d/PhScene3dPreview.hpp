#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <chrono>
#include <map>
#include <memory>
#include <string>

class PhAnimationClipResource;
class PhImage;
class PhMesh3dResource;
class PhNode3d;
class PhParticleGraphResource;
class PhParticleResource;
class PhSceneContainer3dResource;
class PhGeometryGraphComponent3d;
class PhGeometryGraphResource;

// Offscreen preview of a 3D scene container file (glb/gltf/fbx/obj): loads the
// file into a private container, instantiates its node hierarchy in a
// throwaway scene, frames the world bounds and renders on demand with an
// orbitable camera. Nothing is published to shared servers, so a session is
// safe on any single thread; GPU work locks PhSceneRuntime::gpuRenderMutex().
// Used by the thumbnail provider (one-shot) and the editor's property preview
// (interactive orbit).
class PH_API PhScene3dPreview {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhScene3dPreview();
  ~PhScene3dPreview();

  PhScene3dPreview(const PhScene3dPreview &) = delete;
  PhScene3dPreview &operator=(const PhScene3dPreview &) = delete;

  // `variants` as PhSceneContainer3dResource::setVariants takes them.
  bool open(const std::string &sourcePath,
            const std::map<std::string, PhVariant> &variants = {});
  // Preview a single mesh (e.g. a container subresource) on a neutral
  // material.
  bool openMesh(std::shared_ptr<PhMesh3dResource> mesh);
  // Preview a saved 3D scene (.scene): uses the scene's own camera when it has
  // one, otherwise frames the whole scene. Orbit is disabled with a scene
  // camera (the author's viewpoint is kept).
  bool openScene(const std::string &scenePath);
  // Preview these nodes, framed on their meshes: loaded ones. They are its own
  // from here on.
  bool openNodes(std::unique_ptr<PhNode3d> root);
  // Preview `clip` on `container`'s model, whose nodes its tracks name by
  // path (the model the clip came with). The container's own resources are
  // drawn as they are and nothing is published. Posed at the clip's start;
  // framed on the model as it was bound, so a clip that walks off can leave
  // the frame.
  bool openAnimation(const PhSceneContainer3dResource &container,
                     std::shared_ptr<PhAnimationClipResource> clip);
  // Preview what an emitter of `particles` sends out, at stillTime(). Framed
  // on where that is; over a dark ground, for light has nothing to be added to
  // on a transparent one. Edits to the asset show at the next setTime().
  bool openParticles(std::shared_ptr<PhParticleResource> particles);
  // What a particle graph makes of plain particles that would stay where they
  // are born, in a ball a metre wide. The same otherwise.
  bool openParticleGraph(std::shared_ptr<PhParticleGraphResource> graph);
  // Preview the solid of a geometry graph, in a box two metres wide. It is
  // there from the first render on that the graph has a shader for.
  bool openSolid(std::shared_ptr<PhGeometryGraphResource> graph);
  // Its geometry, made of a cube of one metre where it is one of the mesh there
  // is. It follows the graph as setTime() is called, and is framed anew where
  // it gets much larger or smaller.
  bool openGeometry(std::shared_ptr<PhGeometryGraphResource> graph);
  // The one of the two the graph has; its geometry where it has both.
  bool openGeometryGraph(std::shared_ptr<PhGeometryGraphResource> graph);
  // What makes that geometry; null when none is open.
  PhGeometryGraphComponent3d *geometry() const;
  // Until what is open is there to be seen, at most `timeout`; false when there
  // is nothing by then.
  bool settle(std::chrono::milliseconds timeout);
  bool isOpen() const;
  void close();

  // Turn the camera around the framed center by these angles, radians (see
  // PhPreviewOrbit3d: nothing stops it at the poles). Starts at a 3/4 view,
  // where resetView() returns, framing particles anew. A scene's own camera is
  // not turned.
  void rotate(float yaw, float pitch);
  void resetView();

  // How long what is open plays, seconds: a clip's length, or for particles,
  // which never end, long enough to see them all born and die. 0 for a still.
  double duration() const;
  // The moment that says most in one picture: a clip's start, and particles
  // once the first are about to die.
  double stillTime() const;
  // Pose the model `seconds` into the clip and bend its skins, bring the
  // particles to that long after they began, or have a solid's graph read that
  // time.
  void setTime(double seconds);

  // Render the current view into a size x size RGBA frame (null on failure).
  std::shared_ptr<PhImage> render(int size);
};
