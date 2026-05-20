#include "PhRandom.hpp"

#include <random>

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

void PhRandom::setSeed(uint32_t seed) { s_engine.seed(seed); }
