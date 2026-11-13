#pragma once

#include "PhKimodoSkeleton.hpp"
#include <PhBvh.hpp>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

// What a generation runs with, taken from PhKimodoSettings on the graph
// thread (phKimodoConfig) so that the worker never reads settings.
struct PhKimodoConfig {
  std::string motionModel; // resolved paths
  std::string textEncoder;
  int device = 0; // PhKimodoSettings::Device
  int cpuThreads = 0;
  int diffusionSteps = 20;
};

PhKimodoConfig phKimodoConfig();

// One prompt of a motion, and how long it lasts.
struct PhKimodoSegment {
  std::string prompt;
  double seconds = 4.0;
};

// A prompt's parts: one per non-empty line, each `seconds` long.
std::vector<PhKimodoSegment> phKimodoSegments(const std::string &prompt,
                                              double seconds);

struct PhKimodoRequest {
  // Played one after another, each continuing from the one before.
  std::vector<PhKimodoSegment> segments;
  uint64_t seed = 0;
  int diffusionSteps = 0; // 0 = the config's
  float textGuidance = 2.0f;
  int transitionFrames = 5;
};

struct PhKimodoResult {
  PhBvhTake take; // empty on failure
  std::string error;
};

// Kimodo in this process: the model loaded on first use and kept (a motion
// model is a gigabyte; the text encoder streams its layers from disk per
// prompt), reloaded when the config names other files or another device.
// Prompts are encoded once: their embeddings are kept in memory and under
// cache://kimodo/embeddings, keyed by the prompt and the text encoder.
//
// generate() blocks for seconds to a minute and runs one at a time; call it
// off the graph thread.
class PhKimodoRuntime {
public:
  static constexpr double kFps = 30.0;
  static constexpr double kMaxSegmentSeconds = 10.0;

  static std::shared_ptr<PhKimodoRuntime> instance();

  PhKimodoRuntime();
  ~PhKimodoRuntime();
  PhKimodoRuntime(const PhKimodoRuntime &) = delete;
  PhKimodoRuntime &operator=(const PhKimodoRuntime &) = delete;

  PhKimodoResult generate(const PhKimodoConfig &config,
                          const PhKimodoRequest &request);
  void unload();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
