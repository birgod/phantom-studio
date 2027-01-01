#pragma once

#include "animation/PhAnimationChannel.hpp"
#include "core/PhColor.hpp"
#include "core/PhGradient.hpp"
#include "math/PhVector.hpp"

// Where a particle begins and which way it sets off: a sphere's outwards, a
// cone's up (+Y) and leaning out towards its rim, the others' up.
enum class PhParticleShape { Point, Sphere, Box, Cone, Circle, Line };
enum class PhParticleFacing {
  Billboard, // towards the camera
  Stretched, // towards it too, and as long as the particle is fast
  Ribbon,    // a single band through all of them, in the order they were born
};
enum class PhParticleBlend { Additive, Alpha };
// What comes of running into something (PhParticleSystem::Collider).
enum class PhParticleCollision {
  None, // they go through
  Bounce,
  Die,
};

// What they are together, when they keep out of one another's way.
enum class PhParticleMatter {
  None,   // nothing: they pass through one another
  Liquid, // it finds its level
  Sand,   // it lies in heaps
  Snow,   // it holds together, packs and breaks
  Mud,    // it stays as it was pushed
  Jelly,  // it goes back to how it was
};

// When particles are born of others.
enum class PhParticleEvent {
  Alive, // all the while one of the others lives
  Death,
  Hit,    // whenever it runs into something
  Splash, // where a liquid is whipped up
};

// What a kind of particle is: how it comes, moves, ages and looks. Lengths are
// the space's own (metres in 3D), up is +Y. A pair is a range each particle
// draws its own number from.
struct PhParticleSettings {
  static constexpr int MaxParticles = 4'000'000;

  // ── Coming ────────────────────────────────────────────────────────────────
  float rate = 50.0f; // a second
  int burst = 0;      // at once, when the emitter begins and at every loop
  int maxParticles = 10000;
  PhVector2f lifetime{1.0f, 2.0f}; // seconds

  PhParticleShape shape = PhParticleShape::Cone;
  // Sphere, Cone, Circle: x is the radius. Box: the sides. Line: x is the
  // length.
  PhVector3f shapeSize{0.1f, 0.1f, 0.1f};
  bool surfaceOnly = false;
  // Degrees: how far from its direction a particle may set off, and how far
  // out a cone's lean at its rim.
  float spread = 15.0f;
  PhVector2f speed{1.0f, 2.0f};

  // ── Moving ────────────────────────────────────────────────────────────────
  PhVector3f gravity{0.0f, 0.0f, 0.0f}; // acceleration
  // The air: how fast it takes a particle along (a second), and its velocity.
  // ⚠️ Without drag there is no air, and the wind does nothing.
  float drag = 0.0f;
  PhVector3f wind{0.0f, 0.0f, 0.0f};
  // Curl noise: an acceleration that swirls without gathering particles up.
  float turbulence = 0.0f;
  float turbulenceSize = 1.0f; // of a swirl
  float turbulenceSpeed = 0.2f;
  // Accelerations round the emitter's +Y, and towards it.
  float vortex = 0.0f;
  float attraction = 0.0f;
  // Back to where on the shape or the source each was born, wherever that is
  // now: an acceleration for each metre away, and how it comes to rest there,
  // 1 without swinging past and 0 never.
  float returnStrength = 0.0f;
  float returnDamping = 1.0f;

  PhParticleCollision collision = PhParticleCollision::None;
  // Of the speed into a surface, how much they come back with.
  float bounce = 0.4f;
  float friction = 0.2f; // Coulomb's
  // How large they are to what they hit, of their size.
  float collisionSize = 0.5f;

  // ── One another ───────────────────────────────────────────────────────────
  // How near two are when they take notice of one another, those of one
  // emitter.
  float neighborDistance = 0.3f;
  float repulsion = 0.0f; // acceleration from one that is in the same place
  float cohesion = 0.0f;  // and to the middle of them all, at the distance
  float alignment = 0.0f; // how fast one takes after their velocity, a second
  // The speed each keeps up by itself, whichever way it goes; 0 for none.
  float cruiseSpeed = 0.0f;
  bool isFlocking() const {
    return neighborDistance > 0.0f &&
           (repulsion != 0.0f || cohesion != 0.0f || alignment > 0.0f);
  }

  // Or they are a matter, no more of them in a place than there is room for:
  // so far apart where they lie still.
  PhParticleMatter matter = PhParticleMatter::None;
  float liquidSpacing = 0.05f;
  // Of sand, how steep a heap of it lies, in degrees, and how it holds
  // together, 0 dry to 1 wet.
  float reposeAngle = 35.0f;
  float clumping = 0.0f;
  // Of snow, mud and jelly, in kilopascals: how hard it is to press, or of mud
  // what it bears before it gives.
  float firmness = 5.0f;
  // Of a liquid.
  float viscosity = 1.0f; // how fast one takes after those round it, a second
  // How strongly those near one another hold together: an acceleration.
  float surfaceTension = 0.0f;
  bool isLiquid() const {
    return matter == PhParticleMatter::Liquid && liquidSpacing > 0.0f;
  }
  // One that PhMatterSolver moves.
  bool isSolid() const {
    return matter > PhParticleMatter::Liquid && liquidSpacing > 0.0f;
  }
  bool hasMatter() const { return isLiquid() || isSolid(); }
  // Shown as one surface round them all (PhLiquidSurface), in 3D.
  bool liquidSurface = false;
  float surfaceDetail = 0.5f; // how large its cells are, of the spacing
  int surfaceSmoothing = 2;   // how many times it is evened out

  // ── Looking ───────────────────────────────────────────────────────────────
  PhVector2f size{0.05f, 0.1f};
  PhVector2f rotation{0.0f, 0.0f}; // degrees
  PhVector2f spin{0.0f, 0.0f};     // degrees a second
  // A particle's own colour is somewhere between the two.
  PhColor color{1.0f, 1.0f, 1.0f, 1.0f};
  PhColor colorTo{1.0f, 1.0f, 1.0f, 1.0f};
  float brightness = 1.0f;

  // Over a particle's life, 0 at its birth and 1 at its end: factors on its
  // size, speed and colour. A curve without keys is 1.
  PhAnimationChannel sizeOverLife;
  PhAnimationChannel speedOverLife;
  PhGradient colorOverLife{{{0.0f, PhColor(1.0f, 1.0f, 1.0f, 1.0f)},
                            {1.0f, PhColor(1.0f, 1.0f, 1.0f, 0.0f)}}};

  PhParticleFacing facing = PhParticleFacing::Billboard;
  // Stretched: seconds of its flight a particle is long, on top of its size.
  float stretch = 0.05f;
  // Seconds of the way it came that a particle draws behind it, narrowing from
  // `trailWidth` of its size to nothing; 0 for none. It outlives the particle.
  float trail = 0.0f;
  float trailWidth = 0.5f;
  PhParticleBlend blend = PhParticleBlend::Additive;
  // Metres in front of a surface over which they fade into it, in 3D; 0 cuts
  // them off where they meet.
  float softness = 0.0f;
  // How much of their brightness is up to the light they are in, in 3D: 0 they
  // shine by themselves, 1 they are dark without any.
  float lighting = 0.0f;
  // How much that light is on them as on a ball, 0 to 1, brighter on the side
  // it comes from; at 0 one is as bright all over.
  float roundness = 0.0f;
  // Lines from each to those near it, in the colours of the two, fading out up
  // to `linkDistance`; 0 for none.
  float linkDistance = 0.0f;
  int linkMost = 3; // of each to younger ones: the nearest
  float linkWidth = 0.005f;
  float linkOpacity = 0.5f;
  // The texture (PhParticleSystem::Picture) as a sheet of pictures, played
  // once over the life, or at `sheetRate` a second when that is above 0.
  int sheetColumns = 1;
  int sheetRows = 1;
  float sheetRate = 0.0f;
};
