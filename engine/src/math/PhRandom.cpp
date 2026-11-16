#include "math/PhRandom.hpp"

#include <array>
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
  std::array<uint8_t, 16> bytes{};
  for (auto &byte : bytes) {
    byte = static_cast<uint8_t>(randUint32() & 0xFF);
  }
  bytes[6] = static_cast<uint8_t>((bytes[6] & 0x0f) | 0x40);
  bytes[8] = static_cast<uint8_t>((bytes[8] & 0x3f) | 0x80);

  return std::format("{:02x}{:02x}{:02x}{:02x}-{:02x}{:02x}-{:02x}{:02x}-"
                     "{:02x}{:02x}-{:02x}{:02x}{:02x}{:02x}{:02x}{:02x}",
                     bytes[0], bytes[1], bytes[2], bytes[3], bytes[4], bytes[5],
                     bytes[6], bytes[7], bytes[8], bytes[9], bytes[10],
                     bytes[11], bytes[12], bytes[13], bytes[14], bytes[15]);
}

void PhRandom::setSeed(uint32_t seed) { engine.seed(seed); }
