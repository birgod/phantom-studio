#include "math/PhRandom.hpp"

#include <cstdint>
#include <format>
#include <random>

namespace {
thread_local std::mt19937 engine{std::random_device{}()};
} // namespace

float PhRandom::randFloat(float min, float max) {
  std::uniform_real_distribution<float> dist(min, max);
  return dist(engine);
}

double PhRandom::randDouble(double min, double max) {
  std::uniform_real_distribution<double> dist(min, max);
  return dist(engine);
}

int PhRandom::randInt(int min, int max) {
  std::uniform_int_distribution<int> dist(min, max);
  return dist(engine);
}

uint32_t PhRandom::randUint32() {
  std::uniform_int_distribution<uint32_t> dist;
  return dist(engine);
}

bool PhRandom::randBool() {
  std::bernoulli_distribution dist(0.5);
  return dist(engine);
}

std::string PhRandom::randId() {
  // Not the engine above: a seed set to repeat a sequence would repeat the ids
  // too, and its 32 bits of seed are too few to keep ids apart across runs.
  thread_local std::mt19937_64 ids = [] {
    std::random_device device;
    std::seed_seq seed{device(), device(), device(), device(),
                       device(), device(), device(), device()};
    return std::mt19937_64(seed);
  }();
  // A version 4 UUID.
  const uint64_t high = (ids() & ~0xf000ull) | 0x4000ull;
  const uint64_t low = (ids() & ~(0xc0ull << 56)) | (0x80ull << 56);
  return std::format("{:08x}-{:04x}-{:04x}-{:04x}-{:012x}", high >> 32,
                     (high >> 16) & 0xffff, high & 0xffff, low >> 48,
                     low & 0xffffffffffffull);
}

void PhRandom::setSeed(uint32_t seed) { engine.seed(seed); }
