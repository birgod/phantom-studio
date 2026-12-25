#pragma once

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
};
// Where it works.
enum class PhParticleForceArea { Everywhere, Sphere, Box };

struct PhParticleForce {
  PhParticleForceKind kind = PhParticleForceKind::Attract;
  PhParticleForceArea area = PhParticleForceArea::Sphere;
  // Metres a second each second; of a wind the metres a second it blows at.
  float strength = 5.0f;
  // Wind: how fast it takes one along, a second. One that blows at 0 brakes.
  // Surface: how fast they are braked where it works.
  float grip = 2.0f;
  // How much of the way from the edge to the middle it takes to come to its
  // full strength; 0 has all of it right from the edge.
  float falloff = 0.5f;
  // Works round the area in place of in it.
  bool outside = false;
  float turbulenceSize = 1.0f; // of a swirl
  float turbulenceSpeed = 0.2f;
  float reach = 1.0f; // of a surface, in metres from it; 0 has no end
};
