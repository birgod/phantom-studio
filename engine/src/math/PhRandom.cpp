#include "PhRandom.hpp"

#include <array>
#include <iomanip>
#include <random>
#include <sstream>

static thread_local std::mt19937 s_engine{std::random_device{}()};

float PhRandom::randFloat(float min, float max) {
  std::uniform_real_distribution<float> dist(min, max);
  return dist(s_engine);
}

double PhRandom::randDouble(double min, double max) {
  std::uniform_real_distribution<double> dist(min, max);
  return dist(s_engine);
}

int PhRandom::randInt(int min, int max) {
  std::uniform_int_distribution<int> dist(min, max);
  return dist(s_engine);
}

uint32_t PhRandom::randUint32() {
  std::uniform_int_distribution<uint32_t> dist;
  return dist(s_engine);
}

bool PhRandom::randBool() {
  std::bernoulli_distribution dist(0.5);
  return dist(s_engine);
}

std::string PhRandom::randId() {
  std::array<uint8_t, 16> bytes{};
  for (auto &byte : bytes) {
    byte = static_cast<uint8_t>(randInt(0, 255));
  }
  bytes[6] = static_cast<uint8_t>((bytes[6] & 0x0f) | 0x40);
  bytes[8] = static_cast<uint8_t>((bytes[8] & 0x3f) | 0x80);

  std::ostringstream ss;
  ss << std::hex << std::setfill('0');
  for (size_t i = 0; i < bytes.size(); ++i) {
    if (i == 4 || i == 6 || i == 8 || i == 10) {
      ss << '-';
    }
    ss << std::setw(2) << static_cast<int>(bytes[i]);
  }
  return ss.str();
}

void PhRandom::setSeed(uint32_t seed) { s_engine.seed(seed); }
