#pragma once

#include "core/PhSignal.hpp"
#include "core/PhSubsystem.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// What becomes of the scenes of a state as another takes over.
enum class PhSceneLeave {
  Stop,  // stopped and kept open: quick to come back to, from its beginning
  Pause, // kept where it is: it goes on from there when it is entered again
  Close, // stopped and closed: its memory is free, and it is read anew
};

// One state of a Scene Flow: the scenes that play while it is on.
struct PH_API PhSceneFlowState {
  std::string id; // the node's
  std::string name;
  // The ids of their assets. The first is the one the state is over with.
  std::vector<std::string> scenes;
  PhSceneLeave onLeave = PhSceneLeave::Stop;
  // The ids of the states that can come after it, the likeliest first: what
  // they draw on is read ahead.
  std::vector<std::string> next;

  bool operator==(const PhSceneFlowState &) const = default;
};

// What a Scene Flow comes to, as its graph says it.
struct PH_API PhSceneFlowPlan {
  std::vector<PhSceneFlowState> states;
  // Scenes that play with every state.
  std::vector<std::string> alwaysOn;

  bool operator==(const PhSceneFlowPlan &) const = default;
};

// What the director is doing to have the next state on.
enum class PhSceneFlowPhase {
  Settled,  // nothing: the state that is on is the one that was asked for
  Reading,  // what its scenes draw on is being read
  Opening,  // its scenes are being opened
  Loading,  // the rest of what they use is on its way
  Starting, // they play, and have not made their first step
};

enum class PhSceneFlowEventKind {
  Entered,
  Left,
  Finished, // what its first scene plays came to its end
  Failed,   // it could not be entered, or a scene of it no longer answers
};

struct PH_API PhSceneFlowEvent {
  uint64_t sequence = 0;
  PhSceneFlowEventKind kind = PhSceneFlowEventKind::Entered;
  std::string stateId;
  std::string message; // why, of one that failed
};

// How a Scene Flow is doing.
struct PH_API PhSceneFlowInfo {
  std::string flowId; // the id of its scene
  std::string name;
  std::string stateId; // of the state that is on; empty before the first
  std::string state;   // its name
  std::string nextId;  // of the one being made ready; empty for none
  std::string next;
  PhSceneFlowPhase phase = PhSceneFlowPhase::Settled;
  double seconds = 0.0; // since the state was entered
  std::string problem;  // why the last one that was asked for did not come
  uint64_t entered = 0; // how many states it has entered
};

// Another scene waits for its turn now, or one no longer does.
struct PH_API PhSceneAirEvent {
  uint64_t revision = 0;
};

// A scene asset, as anything that is not on the engine's thread can read it.
struct PH_API PhSceneAssetInfo {
  std::string id;
  std::string path;
  std::string label; // where it is in the project, without the extension
  bool isFlow = false;
};

/**
 * @brief Has the scenes of a show open, play and go as its Scene Flow says
 *
 * A Scene Flow (PhSceneFlow) is a graph on its scene's own thread: it knows
 * which state is to be next, and nothing of how scenes are opened. It says so
 * here, and hears back what became of it. The director does the rest on the
 * engine's thread.
 *
 * **The state that is on stays on until the next one is ready.** What the next
 * one draws on is read on loading threads, its scenes are opened one at a time,
 * started, and have made a step before the outputs go over to them; only then
 * are the last one's stopped. One that cannot be opened, or does not play,
 * leaves the show where it is and says so (Failed).
 *
 * **Asked for another meanwhile, that one counts.** What was being made ready
 * is let go of. Asking for the state that is on does nothing but that.
 *
 * **On air.** A scene a flow has in any of its states reaches an output only
 * while that state is on (isOffAir). All other scenes do as ever.
 *
 * Several flows may play side by side, each with scenes of its own; one that
 * two of them have is on air while it is for either.
 *
 * A scene somebody else has open -- the editor, as a document -- is played and
 * stopped, and never closed.
 */
class PH_API PhSceneDirector : public PhSubsystem {
public:
  PhSceneDirector();
  ~PhSceneDirector() override;

  bool initialize() override;
  void finalize() override;

  // ── For a flow, from any thread ───────────────────────────────────────────
  // It plays from now on. Returns the sequence its events come after.
  uint64_t begin(const std::string &flowId, const std::string &name,
                 PhSceneFlowPlan plan);
  // It was edited. What is on stays as it is until the next state.
  void setPlan(const std::string &flowId, PhSceneFlowPlan plan);
  // It no longer plays: what it started stops, what it opened closes.
  void end(const std::string &flowId);
  // The state to have on next.
  void enter(const std::string &flowId, const std::string &stateId);

  std::optional<PhSceneFlowInfo> find(const std::string &flowId) const;
  // What happened after `sequence`, oldest first; the last 64 are kept.
  std::vector<PhSceneFlowEvent> eventsSince(const std::string &flowId,
                                            uint64_t sequence) const;

  // ── For everyone, from any thread ─────────────────────────────────────────
  std::vector<PhSceneFlowInfo> flows() const;
  // By the state's name or id, in the flow with this id, or in the only one
  // that plays. False when there is none of that name.
  bool goTo(const std::string &state, const std::string &flowId);
  // Whether the scene waits for its turn in a flow.
  bool isOffAir(const std::string &sceneId) const;
  // Told as what is on air changes, on the engine's thread, once the scenes
  // that are on play.
  PhSignal<PhSceneAirEvent> &airChanged();

  // The project's scenes as they were at the last update.
  std::optional<PhSceneAssetInfo> findSceneAsset(const std::string &id) const;
  // Those a state can have, as PhMeta::OptionsMethod has choices.
  std::string sceneOptions() const;

  // Engine thread.
  void update();
  // Whether the next update has something to do.
  bool isBusy() const;
  // Forgets every flow without touching a scene: the project is closing, and
  // they go with it.
  void clear();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
