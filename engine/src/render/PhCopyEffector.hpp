#pragma once

#include "core/PhColor.hpp"
#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"

// What an effector does to the copies of a mesh it reaches
// (PhMeshCopySettings). The first four, Sound and Picture move, turn, size and
// colour them, each copy as much as the kind says; the others work on what
// those before them did.
enum class PhCopyEffectorKind {
  Move,     // all alike
  Random,   // each its own, as far either way
  Noise,    // those near one another nearly alike
  Wave,     // to and fro
  Aim,      // turns their front (+Z) to its middle
  Hide,     // shrinks them to nothing
  Sound,    // as loud as the band of a sound is that each goes by
  Picture,  // as bright as a picture is where each stands
  Quantise, // puts them on steps
  Spring,   // has them go after where they should be as if on springs
  Smooth,   // evens out what was done to one and to those next to it
};
// Which of a sound's bands each copy goes by.
enum class PhCopyEffectorAlong {
  Number,    // the first copy the lowest, the next the next, and round again
  Distance,  // the lowest at the effector's middle, the highest `size` away
  Direction, // the same, along its front (+Z)
};
// Where it works.
enum class PhCopyEffectorArea { Everywhere, Sphere, Box };

// Lengths are metres in the effector's own frame; how it turns and sizes a copy
// goes by that copy's own axes.
struct PH_API PhCopyEffector {
  PhCopyEffectorKind kind = PhCopyEffectorKind::Move;
  PhCopyEffectorArea area = PhCopyEffectorArea::Sphere;
  // How much of it is done. Below 0 it is done the other way round.
  float strength = 1.0f;
  // As PhParticleForce's.
  float falloff = 0.5f;
  bool outside = false;

  PhVector3f offset{0.0f, 1.0f, 0.0f};
  PhVector3f rotation{0.0f, 0.0f, 0.0f}; // degrees
  PhVector3f scale{1.0f, 1.0f, 1.0f};    // times their own size
  PhColor color{1.0f, 1.0f, 1.0f, 1.0f};
  float colorAmount = 0.0f; // 1: they have that colour, 0: their own

  // Noise: how far apart two are that have nothing to do with one another.
  // Wave: from one crest to the next. Sound: from the lowest band to the
  // highest.
  float size = 2.0f;
  // Noise: how fast it changes. Wave: how many go by a second.
  float speed = 0.5f;
  bool rings = true; // Wave: out from its middle, else along its front (+Z)
  int seed = 0;      // Random, Noise
  PhCopyEffectorAlong along = PhCopyEffectorAlong::Number; // Sound
  // Picture: how large it lies about the middle, upright and seen from the
  // effector's front.
  PhVector2f pictureSize{4.0f, 4.0f};

  // Quantise: from one step to the next along and about the effector's axes,
  // and of their size; 0 for none.
  PhVector3f moveStep{1.0f, 1.0f, 1.0f};
  PhVector3f turnStep{0.0f, 0.0f, 0.0f}; // degrees
  float sizeStep = 0.0f;
  // Spring: how hard it pulls, per second squared, and how soon it comes to
  // rest: 1 without going past, 0 never.
  float springStrength = 60.0f;
  float springDamping = 0.4f;
  int neighbors = 4; // Smooth: how many on either side
  static constexpr int MostNeighbors = 32;

  bool drives() const {
    return kind < PhCopyEffectorKind::Aim ||
           kind == PhCopyEffectorKind::Sound ||
           kind == PhCopyEffectorKind::Picture;
  }
  // Whether it does something else as time goes on.
  bool isMoving() const {
    return strength != 0.0f && speed != 0.0f &&
           (kind == PhCopyEffectorKind::Noise ||
            kind == PhCopyEffectorKind::Wave);
  }
  // Of numbers alone: one that is none would take the copies' bounds with it.
  bool isFinite() const;
  // How far it moves a copy at most, and how many times as large it makes one.
  float farthest() const;
  float largest() const;
  // Of a spring: the seconds until nobody sees it move any more, without an end
  // for one that is not damped; and how many times as far as it was pulled it
  // may swing past.
  double settles() const;
  float overshoot() const;
};
