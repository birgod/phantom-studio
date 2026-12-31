#pragma once

#include "core/PhColor.hpp"
#include "core/PhMesh3d.hpp"
#include "core/PhUvPlacement.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "render/PhLighting3d.hpp"
#include "render/PhMeshVertices.hpp"
#include "render/PhShadingMode.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <optional>

class PhGpuCommandBuffer;
class PhSurfaceMaterial3dResource;
class PhTextureResource;
struct PhFogUniform;
struct PhCutoutShader;
struct PhVertexOffset;
class PhGpuBuffer;

// Per-draw render context passed to PhMaterial3dResource::bind()
struct PhMaterialRenderContext {
  PhMatrix4f mvp;
  PhMatrix4f modelMatrix;
  PhMatrix4f viewProjection;
  PhVector3f cameraPosition;
  // The moment drawn (PhScene::contentTime).
  double time = 0.0;
  // Scene lighting, owned by the caller for the whole view. Null when the
  // caller draws nothing lit; lit materials then bind an empty light block.
  // The environment, when there is one, hangs off it.
  const PhFrameLighting *lighting = nullptr;
  // The air in front of what is drawn; null where there is none, or it comes
  // over the picture later (PhRender3dContext::fog).
  const PhFogUniform *fog = nullptr;
  // How this view wants surfaces shaded. A material may answer with a
  // different shader than its own; see PhSurfaceMaterial3dResource.
  PhShadingMode shadingMode = PhShadingMode::Full;
  // How the mesh being drawn groups its indices. Part of the pipeline, so the
  // material has to know before it binds one.
  PhMesh3d::Topology topology = PhMesh3d::Topology::Triangles;
  // How its vertices lie in vertex buffer 0, likewise.
  PhMeshVertexLayout vertexLayout = PhMeshVertexLayout::Full;
  // Its second texture coordinates; null where it has none. A material that
  // goes by them binds them itself, as vertex buffer 1.
  PhGpuBuffer *secondTexCoords = nullptr;
  // Samples per pixel of the pass (PhRender3dContext::sampleCount), likewise
  // part of the pipeline.
  PhGpuSampleCount sampleCount = PhGpuSampleCount::Count1;
  // The model matrix mirrors (its determinant is negative: a negative scale),
  // which turns every triangle's winding over. Part of the pipeline: the
  // faces that are culled are the other ones.
  bool mirrored = false;
  // Where in its target the view is drawn (xy) and how large it is (zw), in
  // pixels.
  PhVector4f viewport = PhVector4f::Zero();
  // How far what is behind it is; null unless it is there
  // (PhRender3dContext::sceneDepth).
  PhGpuTexture *sceneDepth = nullptr;
  // And what that looks like (PhRender3dContext::sceneColor).
  PhGpuTexture *sceneColor = nullptr;
  // The light that what scatters it gets, in this view, from the corner of the
  // texture on (PhRender3dContext::given). Null where nobody drew it.
  PhGpuTexture *given = nullptr;
  // Which of its turns a material is drawn for (PhMaterial3dResource::turns);
  // -1 for all that it shows at once.
  int turn = -1;
  // What was bound last, for a mesh of the same `lighting`, topology, layout
  // and winding in this view, is that one's: a material that draws with the
  // same pipeline binds only what is its own. Null where there is no telling.
  const PhSurfaceMaterial3dResource *after = nullptr;

  // Which side of a triangle is outside, as facing.hlsli takes it.
  PH_API float facing() const;
  // The world to x, y and w of the view, and to metres along it: what
  // view_spot.hlsli's PhSpotView finds places in a picture of it by. False when
  // there is no telling.
  PH_API bool spotRows(float (&rows)[4][4]) const;
};

class PH_API PhMaterial3dResource : public PhResource {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhMaterial3dResource();
  ~PhMaterial3dResource() override;

  PhMaterial3dResource(const PhMaterial3dResource &) = delete;
  PhMaterial3dResource &operator=(const PhMaterial3dResource &) = delete;

  // Where it draws among the transparent surfaces, which no depth sorts (a
  // face's iris, highlight and lashes lie on one another): lower first, ties
  // in the tree's order and a mesh's slots'.
  virtual int renderOrder() const;
  void setRenderOrder(int order);

  // Called once per draw: bind pipeline, push transforms, bind textures/params.
  // Returns false when the pipeline is not ready (e.g. still loading); the
  // caller must skip the draw to avoid issuing it with no pipeline bound.
  virtual bool bind(PhGpuCommandBuffer &cb,
                    const PhMaterialRenderContext &ctx) = 0;

  // How many times what is drawn with it is drawn for one picture, each time
  // with PhMaterialRenderContext::turn one more: its far side and then its near
  // one, say. Which is what eachTurn does.
  virtual int turns(const PhMaterialRenderContext & /*ctx*/) const { return 1; }
  template <typename Draw>
  void eachTurn(PhMaterialRenderContext &ctx, const Draw &draw) const {
    const int count = turns(ctx);
    for (int turn = 0; turn < count; ++turn) {
      ctx.turn = count > 1 ? turn : -1;
      draw();
    }
    ctx.turn = -1;
  }

  // Called per-primitive: rebind only per-primitive resources (e.g. base color
  // texture)
  virtual void bindSubmesh(PhGpuCommandBuffer &cb) { (void)cb; }

  // Whether this material blends with what is behind it, so the scene draws it
  // in the transparent pass. Opaque by default.
  virtual bool isTransparent() const { return false; }
  // It wants PhMaterialRenderContext::sceneDepth, which only what is drawn over
  // the opaque part of a view can have.
  virtual bool readsSceneDepth() const { return false; }
  // Likewise PhMaterialRenderContext::sceneColor.
  virtual bool readsSceneColor() const { return false; }
  // Transparent, but it blends nothing: what is behind it is in the colour it
  // draws, as through glass that bends it, and it writes its depth. So it is
  // drawn before the others of its order, which it would wipe out.
  virtual bool replacesWhatIsBehind() const { return false; }

  // Light goes into it and comes out beside, as of skin and wax: it is opaque,
  // and what it gets is drawn before (PhFrameLighting::drawsGiven).
  virtual bool scattersLight() const { return false; }

  // Where its shadow has holes: where `texture`'s alpha (read
  // where `placement` has it) times `alpha` falls below `cutoff` -- hair cards,
  // leaves. None casts a solid shadow.
  struct ShadowCutout {
    std::shared_ptr<PhTextureResource> texture;
    float cutoff = 0.0f;
    float alpha = 1.0f;
    PhUvPlacement placement;
  };
  virtual std::optional<ShadowCutout> shadowCutout() const {
    return std::nullopt;
  }
  // Or where a shader of its own says there are holes, at this moment
  // (PhScene::contentTime); it moves the vertices too, where vertexOffset does.
  // Null: it has none.
  virtual std::unique_ptr<const PhCutoutShader> cutoutShader(double time) const;

  // Of one that is transparent, how much of a point it covers, for a view's
  // masks (phDrawMeshDepth): `texture`'s alpha times `alpha` and the vertex
  // colour's. None: all of it, or as shareShader() says.
  struct Share : ShadowCutout {
    // All of it where it is not cut out: light goes through it, but what is
    // behind it is in its own colour (replacesWhatIsBehind).
    bool isWhole = false;
    bool isOneSided = false; // its far side is not drawn
  };
  virtual std::optional<Share> share() const { return std::nullopt; }
  // Of one that is transparent, whether it keeps no more light from what is
  // behind it than its share; a solid shadow else.
  virtual bool translucentShadow() const { return false; }
  // How much of the light on it goes on through where it covers all, 0..1.
  virtual float lightThrough() const { return 0.0f; }
  // Or a shader of its own, that leaves out what is not there in this picture.
  struct ShareOf {
    uint32_t picture = 0; // PhMark's
    uint32_t number = 0;  // tells it from what it lies over
    bool mirrored = false;
    bool bothSides = false; // whichever the material says it has
  };
  virtual std::unique_ptr<const PhCutoutShader>
  shareShader(double time, const ShareOf &of) const;

  // How it moves the vertices of the mesh it is on, at this moment
  // (PhScene::contentTime): what draws the shape of that mesh without the
  // material -- its shadow -- has to move them, too. Null: it does not.
  virtual std::unique_ptr<const PhVertexOffset> vertexOffset(double time) const;
  // The furthest one goes, in metres.
  virtual float vertexReach() const { return 0.0f; }
  // Whether it draws nothing off the mesh, so that a picture the mesh is not in
  // can go without it. ⚠️ Not for one that moves the vertices: how far it says
  // it does is its author's guess.
  virtual bool staysOnMesh() const { return false; }
  // Whether nothing can be seen through a mesh drawn with it: no holes, and
  // every triangle of it is there, but for those facing away of one that is not
  // double-sided. What is behind may then be left out (PhViewOccluders).
  virtual bool isSolid() const { return false; }

  // Whether a texture it samples changes on its own clock (PhTextureResource::
  // isLive: a video, a render texture another scene draws), so a scene showing
  // it has to keep redrawing even while nothing in it changes.
  virtual bool hasLiveTexture() const { return false; }
  // Bring the textures it samples up to date (PhTextureResource::update): a
  // video's newest frame is uploaded here. The other half of hasLiveTexture --
  // a texture said to be live but never updated would keep the scene redrawing
  // a picture that never changes. Called once per step by whatever draws the
  // material; repeats within a step cost nothing, so a material shared by
  // several meshes is fine.
  virtual void updateTextures() {}
};
