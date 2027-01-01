#pragma once

#include "core/PhByteArray.hpp"
#include "core/PhMesh3d.hpp"
#include "core/PhMeshCut.hpp"
#include "core/PhMeshRays.hpp"
#include "math/PhAABB.hpp"
#include "math/PhMatrix.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhMeshProjection.hpp"
#include "render/PhMeshVertices.hpp"
#include "resource/PhResource.hpp"

#include <limits>
#include <memory>
#include <ranges>
#include <vector>

class PhGpuBuffer;
class PhGpuCommandBuffer;
class PhViewOccluders;

/**
 * @brief 3d mesh geometry resource
 *
 * PhMesh3dResource wraps a PhMesh3d (CPU geometry) with GPU buffer resources
 * and resource lifecycle. The geometry itself lives in PhMesh3d so it can be
 * generated / processed / passed around GPU-free.
 */
class PH_API PhMesh3dResource : public PhResource {
public:
  // Canonical geometry types live on PhMesh3d; aliased here for call sites that
  // describe the GPU vertex layout in terms of the mesh resource.
  using Vertex = PhMesh3d::Vertex;
  using PhSubMesh3d = PhMesh3d::PhSubMesh3d;
  using Topology = PhMesh3d::Topology;

private:
  struct Geometry;
  struct Impl;
  std::unique_ptr<Impl> _impl;

  void setGeometry(std::shared_ptr<Geometry> geometry);

public:
  PhMesh3dResource();
  // A resource holding geometry built elsewhere (PhPrimitiveMesh3d, an
  // importer).
  explicit PhMesh3dResource(std::shared_ptr<PhMesh3d> mesh);
  ~PhMesh3dResource() override;

  // Delete copy and move
  PhMesh3dResource(const PhMesh3dResource &) = delete;
  PhMesh3dResource &operator=(const PhMesh3dResource &) = delete;
  PhMesh3dResource(PhMesh3dResource &&) = delete;
  PhMesh3dResource &operator=(PhMesh3dResource &&) = delete;

  // The geometry and its GPU buffers as one, taken whole: what a draw holds
  // for as long as it draws, so a replacement (setMesh, on whichever thread:
  // a skin bends one every frame, an edit regenerates a primitive) can never
  // pair one geometry's buffers with another's counts. The buffers are made on
  // the first ask, on the thread that asks.
  class PH_API View {
  public:
    explicit operator bool() const;
    const PhMesh3d &mesh() const;
    // The same for all that draw from the same buffers (shareMeshFromOwner).
    const void *shape() const;
    // ⚠️ Not always PhMesh3d::Vertex: whatever reads it goes by vertexLayout().
    PhGpuBuffer *vertexBuffer() const;
    PhMeshVertexLayout vertexLayout() const;
    PhGpuBuffer *indexBuffer() const;
    // PhMesh3d::secondTexCoords; null where the mesh has none.
    PhGpuBuffer *secondTexCoordBuffer() const;
    bool isGpuReady() const;
    // Its vertices may be written over in place, by a compute shader of which
    // mesh() does not know, too (setGpuWritable).
    bool isGpuWritten() const;

    // Triangles the GPU made, which alone knows how many: `arguments` say it
    // (PhGpuCommandBuffer::drawIndexedIndirect), of vertices in full. mesh() is
    // empty then. ⚠️ The
    // buffers are the caller's, to be kept for as long as it is drawn.
    static View ofGpu(PhGpuBuffer &vertices, PhGpuBuffer &indices,
                      PhGpuBuffer &arguments);
    // With its buffers bound: a part of it, or all of what the GPU made.
    void draw(PhGpuCommandBuffer &commands, uint32_t indexCount,
              uint32_t instanceCount, uint32_t firstIndex = 0,
              int32_t vertexOffset = 0) const;
    // What of it to draw by `transform`, from its own coordinates to the
    // picture's (PhMeshCutter); all of what comes from no file. ⚠️ Not where a
    // material moves its vertices.
    PhMeshCut seen(const PhMatrix4f &transform,
                   const PhViewOccluders *occluders = nullptr) const;

  private:
    friend class PhMesh3dResource;
    std::shared_ptr<Geometry> _geometry;
    PhGpuBuffer *_vertices = nullptr;
    PhGpuBuffer *_indices = nullptr;
    PhGpuBuffer *_arguments = nullptr;
  };
  View view() const;
  // A coarser one of at most so many triangles still has them in its mesh()
  // when it is on the GPU, to be a PhViewOccluders'.
  static constexpr uint32_t kMostOccluding = 10000;
  // To be drawn by `transform`, from its own coordinates to clip space, into a
  // picture that big: itself, or a coarser one that is nowhere off by more than
  // `pixels` of it (phMakeMeshLevels). Those are made in the background once
  // one is wanted, of what a file holds only: anything else may be another
  // mesh the next moment. ⚠️ Its vertices are not those of mesh().
  //
  // `forEdges`: to have its edges drawn, which are those of the mesh itself as
  // long as they are some `pixels` apart; a coarser one only for them to be.
  View viewSeen(const PhMatrix4f &transform, float width, float height,
                float pixels, bool forEdges = false) const;

  // Some of it, or all.
  struct Piece {
    View view;
    PhMeshCut cut;
  };
  // The coarsest first.
  struct Pieces {
    Piece first;
    std::vector<Piece> others;

    // There is nothing to draw. Else none of them is that.
    bool isNothing() const { return first.cut.isNothing(); }
    template <typename Draw> void each(const Draw &draw) {
      draw(first);
      for (Piece &other : others)
        draw(other);
    }
    // For what hides what is behind it, and is not to be painted over.
    template <typename Draw> void eachFinestFirst(const Draw &draw) {
      for (Piece &other : others | std::views::reverse)
        draw(other);
      draw(first);
    }
  };
  // What to draw of it, for it to look as viewSeen()'s: only what may be in the
  // picture (View::seen), and of a large one each place as coarse as that place
  // may be. ⚠️ The same `transform`, size and `pixels` take the same ones, for
  // all that is drawn of a view, whatever `occluders` leave out.
  Pieces piecesSeen(const PhMatrix4f &transform, float width, float height,
                    float pixels, const PhViewOccluders *occluders = nullptr,
                    bool forEdges = false) const;

  // Replace the geometry: a new one, with buffers of its own; one already in a
  // View stays as it was until its last holder lets it go.
  void setMesh(std::shared_ptr<PhMesh3d> mesh);
  // The same triangles with their vertices elsewhere, as often as every step:
  // the buffers stay, and the caller sends `mesh`'s vertices into
  // vertexBuffer(). Of one that is setGpuWritable. False, and nothing changed,
  // while it has no buffers or they are not of that size: setMesh then.
  bool moveVertices(std::shared_ptr<PhMesh3d> mesh);
  // The geometry now (never null).
  std::shared_ptr<PhMesh3d> mesh() const;
  // Geometry as the container this mesh belongs to read it from its file
  // (PhResourceContainer::refillContent): let go while nothing draws it, and
  // put back by the container when something does. setMesh makes it this
  // mesh's own again, which nothing can read back.
  void setMeshFromOwner(std::shared_ptr<PhMesh3d> mesh);
  // The same, of what another mesh of that container holds: once in memory for
  // both, and drawn together (PhMeshRenderBatch3d).
  void shareMeshFromOwner(const PhMesh3dResource &same);
  // Its geometry was let go and its container is to put it back.
  bool needsOwnerContent() const;

  size_t contentBytes() const override;
  bool canReleaseContent() const override;
  // One whose geometry its container puts back reads the file: not on the
  // thread that asks.
  bool loadsInBackground() const override;

  // The mesh drawn orthographically in its local coordinates, with the mapping
  // back from pixels and the surface under each of `probes`. Throws when
  // there is nothing to draw.
  PhMeshProjection::Result
  project(const PhMeshProjection::View &view,
          const std::vector<PhVector2f> &probes = {}) const;

  // Where a ray in its own coordinates first meets a triangle of it, no further
  // than `farthest`. Many triangles are not all tried (PhMeshRays).
  PhMeshRayHit
  raycast(const PhVector3f &origin, const PhVector3f &direction,
          float farthest = std::numeric_limits<float>::infinity()) const;

  // Geometry accessors delegating to the held PhMesh3d. ⚠️ The ones handing
  // back a reference are for the thread that replaces the geometry; anyone
  // else (a draw) takes a View.
  const PhByteArray &vertexData() const;
  const PhByteArray &indexData() const;
  uint32_t vertexCount() const;
  uint32_t indexCount() const;
  Topology topology() const;
  const std::vector<PhSubMesh3d> &subMeshes() const;

  // Local-space axis-aligned bounds (see PhMesh3d::localBounds), or the
  // ones given, for a mesh whose vertices are moved where the CPU does not
  // see them (skinned on the GPU).
  const PhAABB &localBounds() const;
  void setLocalBounds(const PhAABB &bounds);

  // Its vertex buffer is written to again: by a compute shader (GPU skinning)
  // or by moveVertices. Set before the GPU buffers are made. ⚠️ Whoever writes
  // it says so each time (incrementVersion), or what is kept of the mesh stays
  // as it was: shadows.
  void setGpuWritable(bool writable);

  // GPU resources
  /**
   * @brief Prepare GPU buffers from vertex/index data
   */
  void prepareGpuResources();

  // Of the geometry now. ⚠️ A draw takes a View instead, which knows how its
  // vertices lie (View::vertexLayout), too: these can belong to
  // a geometry replaced before the draw is over.
  PhGpuBuffer *vertexBuffer() const;
  PhGpuBuffer *indexBuffer() const;

  /**
   * @brief Check if GPU resources are ready
   */
  bool isGpuReady() const;

protected:
  void onLoad() override;
  void onUnload() override;
  void onEnable() override;
  void onDisable() override;
};
