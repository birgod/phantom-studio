#pragma once

#include "render/PhFalloff.hpp"

// What a force does to the particles it reaches. Lengths are metres in its own
// frame; round an axis or along it is its own +Y.
enum class PhParticleForceKind {
  Attract, // towards its middle, and with a strength below 0 away from it
  Vortex,  // round its axis
  Wind,    // takes them along its axis, up to a speed
  Turbulence,
  Kill, // they end where it is
  // To the surface of a mesh, and with a strength below 0 away from it; its
  // `area` counts for nothing, but `reach` does.
  Surface,
  // Along with the air of a volume, in its box; its `area` and `strength`
  // count for nothing, but `follow` does.
  Field,
};

struct PhParticleForce : PhFalloff {
  PhParticleForceKind kind = PhParticleForceKind::Attract;
  // Metres a second each second; of a wind the metres a second it blows at.
  float strength = 5.0f;
  // Wind: how fast it takes one along, a second. One that blows at 0 brakes.
  // Surface: how fast they are braked where it works. Field: how fast the air
  // takes them along.
  float grip = 2.0f;
  float turbulenceSize = 1.0f; // of a swirl
  float turbulenceSpeed = 0.2f;
  float reach = 1.0f;  // of a surface, in metres from it; 0 has no end
  float follow = 1.0f; // of a field: how many times the air's velocity

  // Whether it works in an area of its own.
  bool hasArea() const {
    return kind != PhParticleForceKind::Surface &&
           kind != PhParticleForceKind::Field;
  }
};
