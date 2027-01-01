#pragma once

#include "core/PhColor.hpp"
#include "core/PhLease.hpp"
#include "core/PhRef.hpp"
#include "math/PhMatrix.hpp"
#include "math/PhVector.hpp"
#include "media/PhMediaPlayback.hpp"
#include "render/PhAmbientOcclusion.hpp"
#include "render/PhDepthOfField.hpp"
#include "render/PhEnvironmentMap.hpp"
#include "render/PhFog.hpp"
#include "render/PhLightBuffer.hpp"
#include "render/PhLightMapBaker.hpp"
#include "render/PhMotionBlur.hpp"
#include "render/PhMotionPicture.hpp"
#include "render/PhPanoramaRenderer.hpp"
#include "render/PhPostEffects.hpp"
#include "render/PhSceneColor.hpp"
#include "render/PhSceneDepth.hpp"
#include "render/PhScreenReflections.hpp"
#include "render/PhSkyboxRenderer.hpp"
#include "render/PhStereoPanorama.hpp"
#include "render/PhTemporalAntialias.hpp"
#include "render/PhViewPasses.hpp"
#include "scene/3d/PhDrawList3d.hpp"
#include "scene/3d/PhEditorOverlayRenderer.hpp"
#include "scene/3d/PhMeshBends3d.hpp"
#include "scene/3d/PhScene3d.hpp"
#include "scene/3d/PhScenePointers3d.hpp"
#include "scene/3d/PhSceneWalks3d.hpp"
#include "scene/3d/components/PhCameraComponent3d.hpp"

#include <memory>
#include <mutex>
#include <optional>
#include <string>
#include <unordered_map>
#include <vector>

class PhRenderTextureResource;

// PhScene3d's state, shared between the translation units that implement it:
// the scene proper, the frame graph (PhScene3dRender.cpp) and the physics
// bridge (PhScene3dPhysics.cpp). One class, three concerns, one file each.
//
// Nothing outside those can use this even though anyone can include it: Impl
// is a private nested type, so naming it is a compile error
// and reaching _impl is another. C++ access control draws the boundary; this
// header only has to avoid pretending otherwise.

class PhComponent3d;
class PhNode3d;
class PhCameraComponent3d;
class PhProjectorComponent3d;
class PhPanoramicProjectorComponent3d;
class PhReflectionProbeComponent3d;

// What prepareLightMaps produced for one light, carried to the point where the
// frame's lighting is assembled.
struct PhScene3dShadowAssignment {
  size_t lightIndex = 0;
  PhMatrix4f viewProjection = PhMatrix4f::Identity();
  float tileU = 0.0f;
  float tileV = 0.0f;
  float tileExtent = 1.0f;
  // Of one that has other maps for each view: how many, how far off, how many
  // pixels across, and which source of the bake it is.
  int cascades = 0;
  float distance = 0.0f;
  int size = 0;
  size_t source = 0;
  PhSmokeTile smoke;
  PhSmokeTile particles;
};

// Where a source's projected image went in the cookie atlas.
struct PhScene3dCookieAssignment {
  size_t lightIndex = 0;
  PhVector3f tile = PhVector3f(0.0f, 0.0f, 1.0f);
  bool linear = false; // PhLightMapPlacement::cookieLinear
  bool isThere = true; // a decal may have its details alone
  std::array<PhVector3f, 2> details = {PhVector3f(0.0f, 0.0f, 0.0f),
                                       PhVector3f(0.0f, 0.0f, 0.0f)};
};

// Where a camera was at the last two moments it was drawn at.
struct PhScene3dCameraTrack {
  double time = 0.0; // PhScene::contentTime
  PhMatrix4f viewProjection = PhMatrix4f::Identity();
  double previousTime = 0.0;
  PhMatrix4f previous = PhMatrix4f::Identity();
  bool moving = false; // there is a previous one
  uint32_t steps = 0;  // since it began
};

// Where a scene is seen from and how, one picture of it.
struct PhScene3d::SceneEye {
  PhCameraComponent3d::Eye eye;
  std::string name;
};

struct PhScene3d::SceneView {
  PhMatrix4f viewProjection = PhMatrix4f::Identity();
  PhVector3f cameraPosition{0.0f, 0.0f, 0.0f};
  PhVector3f cameraForward{0.0f, 0.0f, 1.0f};
  PhVector3f cameraRight{1.0f, 0.0f, 0.0f};
  PhVector3f cameraUp{0.0f, 1.0f, 0.0f};
  PhScene3dRenderMode mode = PhScene3dRenderMode::Runtime;
  PhShadingMode shadingMode = PhShadingMode::Full;
  // Lit by what the projectors throw.
  bool withProjectors = true;
  // The Overlay pass's things too, in the scene's light.
  bool withOverlay = false;
  // What is shown: the nodes in one of these layers.
  uint32_t layers = 0xffffffffu;
  // PhCameraComponent3d::exposureScale of who looks. Without one the scene's
  // own camera says it.
  std::optional<float> exposure;
  // Not shown, nor what is under it.
  const PhNode3d *without = nullptr;
  // Its meshes and those under it are laid out flat by their texture
  // coordinates, and nothing else is shown.
  PhNode3d *laidOut = nullptr;
  // Through a lens that is sharp at one distance only.
  std::optional<PhFocus> focus;
  // Moving while the shutter is open.
  std::optional<PhViewMotion> motion;
  // Whose picture it is, for what goes by those before it.
  std::string name;
  // Where the camera is, when what is drawn is what one of its eyes sees.
  std::optional<PhVector3f> between;
  // Mirrors what the picture before shows.
  std::optional<PhScreenReflectionsSettings> reflections;
  // Lit by what the picture before shows.
  std::optional<PhBouncedLightSettings> bounces;
  // Laid over the pictures before it, and drawn a little to one side for that.
  struct Steadied {
    PhMatrix4f straight = PhMatrix4f::Identity(); // viewProjection without
    PhVector2f offset{0.0f, 0.0f};                // how far, in pixels
    uint32_t step = 0;                            // which picture it is
  };
  std::optional<Steadied> steadied;
  // Filled with what it holds besides its colours.
  PhViewPasses *passes = nullptr;
  // Null where nothing after the pass reads them.
  PhRender3dRequests *requests = nullptr;
};

struct PhScene3d::Impl {
  std::unique_ptr<PhNode3d> rootNode;
  PhSceneWalks3d::Roster roster;
  PhDrawList3d drawList;
  PhMeshBends3d meshBends;
  // Watched: deleting the camera's node by any path leaves this null rather
  // than pointing at freed memory.
  PhRef<PhCameraComponent3d> runtimeCamera;

  PhColor clearColor = PhColor(0.2f, 0.2f, 0.2f, 1.0f);
  PhColor ambientLight = PhColor(0.1f, 0.1f, 0.1f, 1.0f);

  // What this scene draws for (PhScene3d::plate), and its frame this step.
  PhMediaPlayback plate;
  std::shared_ptr<const PhVideoFrame> plateFrame;
  uint64_t plateCount = 0;
  bool plateLoaded = false;
  PhRef<PhSensorSourceResource> stepDevice;
  // While the scene is loaded: the device steps it.
  PhLease<PhSensorSourceResource> stepDeviceUse;
  std::string stepSensor;

  PhEditorOverlayRenderer overlayRenderer;
  PhSkyboxRenderer skyboxRenderer;
  PhPanoramaRenderer panorama;
  PhStereoPanorama stereoPanorama;
  // The depth maps and projected images this frame's light sources need. Owns
  // the atlases and decides when a bake can be skipped; the scene only says
  // what the sources are and how to draw the geometry.
  PhLightMapBaker lightMaps;
  // Where cameras stood when they last drew the scene, for what casts a shadow
  // only while one of them sees it (PhVisibleRangeComponent3d).
  struct Eye {
    std::string camera; // its id
    PhVector3f at;
    uint64_t round = 0; // the lightMapRound of that
  };
  std::vector<Eye> eyes;
  uint64_t lightMapRound = 0;
  void noteEye(const std::string &camera, const PhVector3f &at);
  // Of the view being drawn.
  PhLightBuffer lightBuffer;
  std::vector<PhScene3dShadowAssignment> frameShadows;
  std::vector<PhScene3dCookieAssignment> frameCookies;
  // Which atlas tile each projector's occlusion map went to this frame.
  std::unordered_map<const PhProjectorComponent3d *, PhVector3f>
      frameProjectorTiles;
  std::unordered_map<const PhPanoramicProjectorComponent3d *, PhVector3f>
      framePanoramicTiles;
  // The environment resolved for this frame by prepareEnvironment(), valid
  // until the next call. Empty when the scene has none.
  PhEnvironmentRenderData frameEnvironment;
  // Whose layers its sky is in, and those of the fog.
  uint32_t frameSkyLayers = 1;
  uint32_t frameFogLayers = 1;
  bool hasFrameEnvironment = false;
  // The step a live one was last convolved in.
  uint64_t environmentEpoch = 0;
  // What the Reflection Probes saw last, for what is about each; refreshed by
  // prepareLightMaps, which has them look first.
  struct FrameProbe {
    PhReflectionProbeComponent3d *probe = nullptr;
    PhEnvironmentRenderData data;
  };
  std::vector<FrameProbe> frameProbes;
  uint64_t probeEpoch = 0;
  // Collected with it.
  PhPostEffects frameEffects;
  std::optional<PhFogSettings> frameFog;
  PhRender3dRequests frameRequests;
  // The view being drawn's.
  PhSceneDepth sceneDepth;
  PhSceneColor sceneColor;
  // What surfaces that scatter light get of it, and their depth.
  std::unique_ptr<PhGpuTexture> given;
  std::unique_ptr<PhGpuTexture> givenDepth;
  PhFogRenderer fog;
  // Once a view asks for them.
  std::unique_ptr<PhAmbientOcclusion> ambientOcclusion;
  std::unique_ptr<PhDepthOfField> depthOfField;
  std::unique_ptr<PhMotionBlur> motionBlur;
  std::unique_ptr<PhTemporalAntialias> temporal;
  std::unique_ptr<PhScreenReflections> reflections;
  std::unique_ptr<PhMotionPicture> motionPicture;
  // By the camera's id, while an effect goes by how it moves.
  std::unordered_map<std::string, PhScene3dCameraTrack> cameraTracks;
  // How long before contentTime() what is drawn is taken to be, in seconds:
  // pictures drawn for the ones after them (drawSettledLocked).
  double pictureLag = 0.0;
  // What is drawn is for one picture that no other follows (drawAloneLocked).
  bool standsAlone = false;

  std::vector<PhComponent3d *> priorityHandlers;
  // Set up with the scene.
  std::optional<PhScenePointers3d> pointers;

  // Offscreen cameras draw once per step (see claimOffscreenFrame). Epoch 0
  // means no runtime is counting steps, and every caller draws.
  uint64_t renderEpoch = 0;
  uint64_t offscreenEpoch = 0;
  // The version each target texture had when it was last drawn into. A
  // texture's version moves when its colour target is rebuilt, which leaves it
  // empty until drawn into again.
  std::unordered_map<const PhRenderTextureResource *, uint64_t>
      offscreenVersions;

  std::mutex renderMutex;
  std::vector<std::unique_ptr<PhNode3d>> pendingDestroyNodes;
};
