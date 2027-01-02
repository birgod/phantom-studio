#pragma once

#include "core/PhSignal.hpp"
#include "core/PhSubsystem.hpp"
#include "reflection/PhApi.hpp"
#include "scene/PhSceneBoard.hpp"
#include "scene/PhScenePins.hpp"
#include "scene/PhSceneProgram.hpp"

#include <cstdint>
#include <map>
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

// A picture of one scene given to a Scene Input of another, both by the ids of
// their assets: they need not be open.
struct PH_API PhSceneWire {
  std::string from;
  PhScenePicture picture; // but for its sceneId
  std::string to;
  std::string input; // the component's id
  PhSceneWireSync sync = PhSceneWireSync::Auto;

  bool operator==(const PhSceneWire &) const = default;
};

// One state of a Scene Flow: the scenes that play while it is on.
struct PH_API PhSceneFlowState {
  std::string id; // the node's
  std::string name;
  // The ids of their assets. The first is the one the state is over with.
  std::vector<std::string> scenes;
  PhSceneLeave onLeave = PhSceneLeave::Stop;
  // What a Program shows of it (PhProgramLayerComponent): a canvas or a camera
  // of its scenes, by its id or its node's. Empty for the first there is.
  std::string picture;
  // The ids of the states that can come after it, the likeliest first: what
  // they draw on is read ahead.
  std::vector<std::string> next;
  // What its scenes draw with of each other's, while it is on.
  std::vector<PhSceneWire> wires;

  bool operator==(const PhSceneFlowState &) const = default;
};

// A way from one state to another, and how it looks and sounds to take it.
struct PH_API PhSceneFlowWay {
  std::string id;                // the node's
  std::vector<std::string> from; // states; none: from any
  std::vector<std::string> to;   // the nearest first
  PhSceneChange change;

  bool operator==(const PhSceneFlowWay &) const = default;
};

// Whether a flow begins where it was when the show was last on.
enum class PhSceneResume {
  Never,        // with its start
  AfterFailure, // if it was not stopped, but went with the machine
  Always,
};

// What a Scene Flow comes to, as its graph says it.
struct PH_API PhSceneFlowPlan {
  std::vector<PhSceneFlowState> states;
  // Scenes that play with every state.
  std::vector<std::string> alwaysOn;
  std::vector<PhSceneFlowWay> ways;
  // Those that hold in every state, where the state has none to the same input.
  std::vector<PhSceneWire> wires;
  PhSceneResume resume = PhSceneResume::Never;
  // What happens in it is written down (PhSceneFlowJournal).
  bool isLogged = false;

  bool operator==(const PhSceneFlowPlan &) const = default;
};

// What the director is doing to have the next state on.
enum class PhSceneFlowPhase {
  Settled,  // nothing: the state that is on is the one that was asked for
  Reading,  // what its scenes draw on is being read
  Opening,  // its scenes are being opened
  Loading,  // the rest of what they use, and its picture, are on their way
  Ready,    // all of it is there, and it waits to be taken
  Starting, // they play, and have not made their first step
  Changing, // it is on, and the last one is going: picture, sound or both
};

enum class PhSceneFlowEventKind {
  Entered,
  Left,
  Finished, // what its first scene plays came to its end
  Failed,   // it could not be entered, or a scene of it no longer answers
  Unready,  // it could not be made ready: nobody was to see it yet
};

struct PH_API PhSceneFlowEvent {
  uint64_t sequence = 0;
  PhSceneFlowEventKind kind = PhSceneFlowEventKind::Entered;
  std::string stateId;
  std::string message; // why, of one that failed or is not ready
};

// How a Scene Flow is doing.
struct PH_API PhSceneFlowInfo {
  std::string flowId; // the id of its scene
  std::string name;
  std::string within;  // the flow it is a scene of; empty for none
  std::string stateId; // of the state that is on; empty before the first
  std::string state;   // its name
  std::string nextId;  // of the one being made ready; empty for none
  std::string next;
  PhSceneFlowPhase phase = PhSceneFlowPhase::Settled;
  bool isHeld = false;  // that one is to wait, once it is ready, for take()
  double seconds = 0.0; // since the state was entered
  std::string problem;  // why the last one that was asked for did not come
  uint64_t entered = 0; // how many states it has entered
};

// How much there was of a state since its flow began.
struct PH_API PhSceneFlowTally {
  std::string stateId;
  std::string state;
  uint64_t visits = 0;
  double seconds = 0.0; // in all, and until now if it is on
};

// Where a flow goes, for those who go with it on other machines (PhShowFlows):
// the state it has on, or the one it makes ready.
struct PH_API PhSceneFlowLead {
  std::string stateId;
  std::string wayId; // that led to it; empty when none was named
  // Another each time a state is asked for.
  uint64_t turn = 0;
  // Its scenes play, or are to.
  bool isStarted = false;
  // When it takes over, or did (PhShowClock::now); 0 while that is not known.
  int64_t takenNs = 0;
  // The state that is made ready there and waits to be taken; empty for none.
  std::string heldId;

  bool operator==(const PhSceneFlowLead &) const = default;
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
  std::string sceneId; // while it is open; maybe since closed
  std::string file;    // where it is saved
};

// What a scene asset has to be wired with.
struct PH_API PhScenePins {
  bool isKnown = false; // not before its file was read
  std::vector<PhScenePin> pins;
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
 * **Made ready first.** A state can be had ready without being on (prepare):
 * its scenes are open, their first picture is there to be looked at, and they
 * have not begun. It waits for take(), or for being asked for like any other;
 * the show goes on meanwhile, and lets go of it once another state comes.
 *
 * **Two states, one picture.** What is shown of a state goes to whoever shows
 * the flow (PhSceneProgram), and the way to it says how it takes over from the
 * last (PhSceneChange). The last one plays on until that is done; what is asked
 * for meanwhile comes after. The sound of the scenes that go and come fades
 * with it, by the scene (PhAudioStem), whether anybody shows the flow or not.
 *
 * **What a scene is given.** The wires of a state (PhSceneWire) say which
 * picture each Scene Input has while the state is on, and so those of the
 * state that is made ready, and of the one that is going, for scenes only they
 * have (PhSceneWiring). A scene that goes on into the next state is given what
 * that one says, from the moment it takes over.
 *
 * **On air.** A scene a flow has in any of its states reaches an output only
 * while that state is on (isOffAir). All other scenes do as ever.
 *
 * **After the machine went down.** Where a show is played for good the state
 * that is on is kept on the disk, and a flow that says so begins with it. One
 * that did not last twice in a row is not tried a third time: it may be what
 * brings the machine down.
 *
 * **On several machines.** The one that leads a show says where each of its
 * flows goes, and a little ahead when a state takes over (setLeading); on the
 * others nothing else is heard of who asks for a state (follow). Each makes it
 * ready by itself, and they go over at one moment. One that is not ready by
 * then comes as soon as it is, as far into the change as the others are.
 *
 * **A flow in a flow.** A Scene Flow can be a scene of a state: it begins with
 * the state, which has come once the flow has a state of its own on, and ends
 * with it. What it shows is the picture of the state, and its scenes are on air
 * while both are on. Not one it is itself a scene of.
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
  // It does not play: what its scenes are given is as it says all the same,
  // where no flow that plays says otherwise, so that it is seen as it is put
  // together. Until its scene closes.
  void setPreview(const std::string &flowId, PhSceneFlowPlan plan);
  // The state to have on next, and the way that leads to it. Without one it is
  // the first there is from the state that is on, if there is any.
  void enter(const std::string &flowId, const std::string &stateId,
             const std::string &wayId = {});

  // The state it has on again after the machine went down, which the director
  // sees to; empty when it is to begin with its start. Nothing before the
  // director knows.
  std::optional<std::string> beginsAt(const std::string &flowId) const;

  std::optional<PhSceneFlowInfo> find(const std::string &flowId) const;
  // What happened after `sequence`, oldest first; the last 64 are kept.
  std::vector<PhSceneFlowEvent> eventsSince(const std::string &flowId,
                                            uint64_t sequence) const;

  // ── For everyone, from any thread ─────────────────────────────────────────
  std::vector<PhSceneFlowInfo> flows() const;
  // Its states, in the order of its graph.
  std::vector<PhSceneFlowTally> tallies(const std::string &flowId) const;
  // By the state's name or id, in the flow with this id. Without one, in the
  // only one that plays beside those within it, or else in one of these. False
  // when there is none of that name.
  bool goTo(const std::string &state, const std::string &flowId);
  // Makes it ready, and has it wait. Named as with goTo.
  bool prepare(const std::string &state, const std::string &flowId);
  // Has the one that was made ready on, as soon as it is. False for none.
  bool take(const std::string &flowId);
  // It is not to come after all.
  bool letGo(const std::string &flowId);
  // Whether the scene waits for its turn in a flow.
  bool isOffAir(const std::string &sceneId) const;
  // Whether a flow has it open now: it plays and stops as that one says.
  bool isPlayedByFlow(const std::string &sceneId) const;
  // Told as what is on air changes, on the engine's thread, once the scenes
  // that are on play.
  PhSignal<PhSceneAirEvent> &airChanged();

  // The project's scenes as they were at the last update.
  std::optional<PhSceneAssetInfo> findSceneAsset(const std::string &id) const;
  // Likewise, by the id of the scene that is open of it.
  std::optional<PhSceneAssetInfo>
  findSceneAssetOfScene(const std::string &sceneId) const;
  // Those a state can have beside the flows, as PhMeta::OptionsMethod has
  // choices.
  std::string sceneOptions() const;
  // The Scene Flows, and the pictures of those of these scenes that are open.
  // `but`: one that is left out.
  std::string flowOptions(const std::string &but = {}) const;
  std::string pictureOptions(const std::vector<std::string> &scenes) const;
  // Of an open scene as it is; of another as its file has it, once that is
  // read: ask again.
  PhScenePins pinsOf(const std::string &assetId) const;

  // ── For a show of several machines, engine thread ─────────────────────────
  // Whether others go by this one.
  void setLeading(bool leads);
  // Where the flows that play go, by their scenes.
  std::map<std::string, PhSceneFlowLead> leads() const;
  // Where they go elsewhere: a flow in here goes there and nowhere else, all
  // others go by themselves.
  void follow(std::map<std::string, PhSceneFlowLead> leads);
  // Any thread.
  bool isFollowing(const std::string &flowId) const;

  // ── Engine thread ─────────────────────────────────────────────────────────
  // This is the show, and not somebody at work on it: a flow keeps where it is,
  // and begins there again as it says (PhSceneResume).
  void setResumes(bool resumes);
  void update();
  // Whether the next update has something to do.
  bool isBusy() const;
  // Whether a state is asked for and not on yet, so that another update at the
  // same moment brings it nearer: a show driven frame by frame (PhShowClock)
  // has it on in the very frame it is asked for.
  bool isPreparing() const;
  // Whether the next step of its scenes is all a state waits for.
  bool isStarting() const;
  // As many as each has entered (PhSceneFlowInfo::entered), by the flow.
  using Entered = std::map<std::string, uint64_t>;
  Entered entered() const;
  // Of flows that have entered none since.
  bool isPreparing(const Entered &since) const;
  // Forgets every flow without touching a scene: the project is closing, and
  // they go with it.
  void clear();

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
