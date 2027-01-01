#pragma once

#include "core/PhDiagnostic.hpp"
#include "graph/PhShaderGraphCompiler.hpp"
#include "math/PhAABB.hpp"
#include "reflection/PhApi.hpp"

#include <array>
#include <chrono>
#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

class PhGpuPoints;
class PhPointGrid;

// HLSL someone wrote for what becomes of one point, and the compute shader it
// is made into: compiled by a plugin (PhShaderGraphCompiler) off the engine's
// thread and kept in the project's .phantom folder by what the code says, so
// an exported project, which has no compiler, finds it by the same code.
//
// One for all who have the same code.
class PH_API PhPointCode {
public:
  using Values = std::vector<PhPointProgram::Value>;

  // Reads it, and compiles nothing yet.
  static std::shared_ptr<PhPointCode> of(const std::string &code);
  // Compiles all there are that wait for a compiler, or were made by another:
  // after a plugin brought one.
  static void buildAll();

  ~PhPointCode();
  PhPointCode(const PhPointCode &) = delete;
  PhPointCode &operator=(const PhPointCode &) = delete;

  // What it asks for besides the point. Nothing while that cannot be told: it
  // is half written, or there is neither a compiler nor what one made of it.
  std::optional<Values> values() const;

  // Compiles it unless that is done. Returns at once.
  void build();
  // Until no build is under way, at most `timeout`. True when none is.
  bool waitBuilt(std::chrono::milliseconds timeout) const;
  // Null until it is compiled. Any thread.
  std::shared_ptr<const PhPointProgram> program() const;
  // Ok when program() is of the code; Info while it is not known yet.
  PhDiagnostic status() const;
  // Told on the engine's thread after every build.
  void whenBuilt(std::function<void()> told);

  // Takes what was compiled off the disk, of code nobody has any more. Nothing
  // without a compiler to make it again.
  void discard() const;

  // One step of all points.
  struct Step {
    // What comes in. Null: `count` new ones.
    std::shared_ptr<PhGpuPoints> points;
    uint32_t count = 0;
    // What the step before made; null in the first.
    std::shared_ptr<PhGpuPoints> previous;
    uint32_t number = 0;
    double time = 0.0;
    double deltaTime = 0.0;
    // In the order of the program's: one that is not given is what the code
    // says it is then.
    std::vector<std::optional<std::array<double, 4>>> values;
    // What is told of the points made: the code may put them anywhere.
    PhAABB bounds;
    float largest = 1.0f;
    // For code that looks for the points round a place: how far off it finds
    // them, and what is made for that, kept from one step to the next. One of
    // its own without.
    float nearbyReach = 0.1f;
    PhPointGrid *grid = nullptr;
  };
  // Null when the GPU would not.
  static std::shared_ptr<PhGpuPoints> run(const PhPointProgram &program,
                                          const Step &step);

private:
  struct Impl;
  std::shared_ptr<Impl> _impl;

  explicit PhPointCode(std::shared_ptr<Impl> impl);
};
