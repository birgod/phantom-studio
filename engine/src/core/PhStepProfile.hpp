#pragma once

#include "reflection/PhApi.hpp"

#include <array>
#include <cstddef>
#include <cstdint>
#include <memory>
#include <string>
#include <vector>

class PhObject;

// What a step of a scene spends its time on. Every moment of it is one of
// these.
enum class PhStepPart : uint8_t {
  Edits,   // what was sent to the scene: edits, events
  Update,  // its nodes, components, graphs and expressions
  Physics, // less the solving, which has threads of its own
  Content, // the pictures of movies, cameras and streams taken
  Drawing, // what goes out: canvases, outputs, camera feeds
  Views,   // the editor's
  Gpu,     // waiting for the GPU to catch up, or for a turn at it
  Rest,    // telling the others how the scene stands now
  // Waited for on purpose, and no part of what the step takes.
  Scenes,  // the scenes it draws with
  Outputs, // the outputs, that they go before the views
};
inline constexpr size_t kPhStepParts = 10;

// What an object of the scene spends its time on in a step.
enum class PhStepWork : uint8_t { Update, Content, Drawing };
inline constexpr size_t kPhStepWorks = 3;

struct PH_API PhStepRecord {
  uint64_t number = 0;  // counted up, from 1
  int64_t beganNs = 0;  // PhHostClock
  float frameMs = 0.0f; // what a frame has; 0: the scene keeps no rate
  // What it took, less the two waits that are on purpose.
  float stepMs = 0.0f;
  // What the GPU worked for it, as far as is known by now (PhGpuMeter).
  float gpuMs = 0.0f;
  // What the physics took to solve, beside the scene's steps; told by the one
  // that took the result, 0 by the others.
  float solveMs = 0.0f;
  // The scene did not go on by it, for the physics was not done yet: how much
  // of its time that is.
  float heldMs = 0.0f;
  // One that somebody asked for, of a scene that stands still.
  bool isAlone = false;
  std::array<float, kPhStepParts> partMs{};

  float ms(PhStepPart part) const { return partMs[static_cast<size_t>(part)]; }
  // It took longer than a frame has.
  bool isSlow() const { return frameMs > 0.0f && stepMs > frameMs; }
};

// What one object took: a component, a node of a graph. Its own time alone: a
// graph is not charged with its nodes, nor a canvas with its layers.
struct PH_API PhStepCost {
  std::string id;
  std::string name; // as it was when first seen
  std::string typeName;
  std::array<float, kPhStepWorks> workMs{};
  float longestMs = 0.0f; // in one step

  float ms(PhStepWork work) const { return workMs[static_cast<size_t>(work)]; }
  float totalMs() const { return workMs[0] + workMs[1] + workMs[2]; }
};

struct PH_API PhSlowStep {
  PhStepRecord step;
  std::vector<PhStepCost> heaviest; // the heaviest first
};

// Where the time of a scene's steps goes, for as long as somebody asks: a
// Watch. While nobody does, a step pays for a look at a flag.
//
// The runtime says which part of the step it is in, and whatever runs an
// object says so; both speak of the step under way on their thread, and of
// none where there is none (the thread of a graph that runs apart).
class PH_API PhStepProfile {
public:
  // The steps begun while there is one of these are measured, every scene's.
  class PH_API Watch {
  public:
    Watch();
    ~Watch();
    Watch(const Watch &) = delete;
    Watch &operator=(const Watch &) = delete;
  };
  static bool isWatched();

  PhStepProfile();
  ~PhStepProfile();
  PhStepProfile(const PhStepProfile &) = delete;
  PhStepProfile &operator=(const PhStepProfile &) = delete;

  // The step under way, from here to the end of the scope.
  class PH_API Step {
  public:
    Step(PhStepProfile &profile, double frameMs);
    ~Step();
    Step(const Step &) = delete;
    Step &operator=(const Step &) = delete;

    // It is not one to tell of: what was measured until now is let go of, and
    // the rest of it is not measured.
    void forget();
    // It is the only one for now, and so is what the objects took told of it.
    void isAlone();

  private:
    friend class PhStepProfile;
    struct Running;
    void letGo();
    std::unique_ptr<Running> _running; // null: nobody asks
    Running *_outer = nullptr;
  };

  // Something that is done for a step before that begins, from here to the end
  // of the scope: counted with the next one. Within a step it is just that.
  class PH_API Before {
  public:
    explicit Before(PhStepProfile &profile);
    ~Before();
    Before(const Before &) = delete;
    Before &operator=(const Before &) = delete;

  private:
    std::unique_ptr<Step> _step;
  };

  // The step goes on with `part` from now, and back with what it was at when
  // the scope ends.
  class PH_API Part {
  public:
    explicit Part(PhStepPart part);
    ~Part();
    Part(const Part &) = delete;
    Part &operator=(const Part &) = delete;

  private:
    void *_step = nullptr;
    PhStepPart _before = PhStepPart::Rest;
  };
  // The same, with no way back.
  static void enter(PhStepPart part);

  // Of the step under way: see PhStepRecord.
  static void solved(double ms);
  static void held(double ms);

  // `object` works, from here to the end of the scope.
  class PH_API Work {
  public:
    Work(const PhObject &object, PhStepWork work);
    ~Work();
    Work(const Work &) = delete;
    Work &operator=(const Work &) = delete;

  private:
    void *_step = nullptr;
    uint32_t _counted = 0;
    Work *_outer = nullptr;
    PhStepWork _work = PhStepWork::Update;
    int64_t _began = 0;
    int64_t _inner = 0;
  };

  // Whom the GPU works for: the step under way on this thread, told once the
  // work is done. Outlives the profile.
  class PH_API GpuShare {
  public:
    void add(int64_t ns) const;

  private:
    friend class PhStepProfile;
    std::weak_ptr<void> _state;
    uint64_t _number = 0;
  };
  static GpuShare gpuShare();

  // ── What came of it. Any thread. ─────────────────────────────────────────

  // The steps of the last minute (kSteps of them at most) after the one
  // numbered `after`, the oldest first.
  static constexpr size_t kSteps = 3600;
  std::vector<PhStepRecord> steps(uint64_t after = 0) const;
  // What the objects took, a step's average over the last half second, the
  // heaviest first: kCosts of them at most.
  static constexpr size_t kCosts = 100;
  std::vector<PhStepCost> costs() const;
  // The last steps that took longer than a frame, the newest first, with what
  // was heaviest in them.
  static constexpr size_t kSlowSteps = 100;
  std::vector<PhSlowStep> slowSteps() const;
  // Forgets them all.
  void clear();

private:
  struct State;
  std::shared_ptr<State> _state;
};
