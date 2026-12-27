#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"
#include "serialization/PhArchive.hpp"

#include <memory>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

enum class PhGraphExecution;
class PhGraphContainer;
class PhGraph;

enum class PhGraphRunState {
  Queued,
  Running,
  Succeeded,
  // A node failed and nothing in the graph takes the failure up.
  Failed,
  // Asked to, or it took longer than its Graph Input allows.
  Stopped,
  // It has a Graph Output and came to rest without reaching it: a branch that
  // leads nowhere. Not a success -- whoever called waits for a result.
  NoOutput,
};

// One value a graph takes or gives, as a line of its Graph Input or Output
// declares it:
//
//   name
//   name: what it is
//   speed (number) = 0.5: how fast, in m/s
//   level (number 0..1) = 0.5
//   address (text) = "http://host:80/"
//   arm (asset)
//   robot (node): a node of a scene, by its id
struct PhGraphParameter {
  std::string name;
  std::string type = "any"; // of its pin; "exec" for a pulse
  std::string description;
  // What it is when nobody gives it.
  PhVariant fallback;
  // What a number goes from and to, for whoever makes a slider of it: nobody
  // is held to it.
  std::optional<double> min;
  std::optional<double> max;
  // Of a number that is one of a few: a list of {name, value}.
  PhVariant choices;

  bool isExec() const { return type == "exec"; }

  // Nothing for a line that names none.
  static PH_API std::optional<PhGraphParameter> parse(std::string_view line);
};

// The same as values, for a panel or an assistant: a list of {name, type,
// description, default, min, max, choices}, `pulse` for one that is fired.
PH_API PhVariant
phDescribeParameters(const std::vector<PhGraphParameter> &parameters);
// And as the JSON Schema of an object of them, for a tool; pulses are left
// out.
PH_API PhArchive
phParameterSchema(const std::vector<PhGraphParameter> &parameters);

// What a graph is to whoever uses it: what its Graph Input and Outputs say.
struct PhGraphSignature {
  std::string description;
  std::vector<PhGraphParameter> inputs;
  std::vector<PhGraphParameter> outputs;
  double timeout = 600.0; // seconds

  const PhGraphParameter *input(std::string_view name) const;
};

// A graph as its file has it: read once, instantiated by each run and each
// node that is one of it.
struct PhGraphDefinition {
  // What people call it, and the asset it is from (empty for an open graph).
  std::string name;
  std::string assetPath;
  std::string assetId;
  PhArchive archive;
  // What it is made of (PhGraph::family): empty for one that plays, else a part
  // of graphs that are made into shaders.
  std::string family;
  // A Graph: run from its Graph Input to its Graph Output's finish. Otherwise
  // an open Graph Scene's graph, run for an event when it is OneShot.
  bool isGraph = false;
  PhGraphExecution execution{}; // a Graph Scene's
  PhGraphSignature signature;
  // The Graph Input's id; empty when it has none.
  std::string inputNode;
  bool hasOutput = false;
  // The graphs its Graph nodes are.
  std::vector<std::string> parts;
  // The types of its nodes, and of the objects and assets they hold, that
  // nothing registered as it was read: their plugins were off, so an instance
  // of it has absent nodes in their place, or nodes without those values.
  std::vector<std::string> absentTypes;
  // Why it cannot be used; empty when it can.
  std::string error;
  // The graph loaded and never played: it holds what the runs draw on (a
  // model, a database's connection) from one run to the next.
  std::shared_ptr<PhGraph> keeper;
};

// The graph `archive` is. Any thread; leaves `keeper` out.
PH_API PhGraphDefinition phReadGraph(PhArchive archive, std::string name,
                                     std::string family = {});

// How a Graph node or a Group plays what is in it: whoever plays it decides.
enum class PhGraphMode {
  // "start" runs it until its Graph Output finishes, stepped every frame
  // meanwhile, and "cancel" ends it (PhGraphSession).
  Started,
  // Spliced into the graph it is in, stepped with it every frame: no delay
  // at its edges.
  Always,
};

// The pins a node that plays a graph so has for running it, beside what the
// graph declares.
std::vector<std::string_view> phRunInputs(PhGraphMode mode);
std::vector<std::string_view> phRunOutputs(PhGraphMode mode);

// Why a run could not have these nodes, parts and all; empty when it can. What
// runs for as long as its graph does never ends one, but for a trigger
// (PhMeta::StartsRuns) where the run starts. `apart`: the contents of a For
// Each or an embedded Graph, where none does.
PH_API std::string phWhyNotRun(const PhGraphContainer &contents,
                               bool apart = false);

// One run, as it is told about.
struct PH_API PhGraphRunInfo {
  std::string id;
  std::string graph; // the asset's path, or the open graph's name
  // The graph's own id, the same in its file and open with unsaved edits.
  std::string graphId;
  std::string caller; // the run that called it, if one did
  PhGraphRunState state = PhGraphRunState::Queued;
  PhVariant input;
  // An object of the Graph Outputs' values by name.
  PhVariant output;
  std::string error;
  // The node that failed, as the graph's file names it.
  std::string nodeId;
  std::string nodeName;
  double startedAt = 0.0; // seconds since 1970, 0 while queued
  double duration = 0.0;  // seconds

  bool isOver() const {
    return state != PhGraphRunState::Queued &&
           state != PhGraphRunState::Running;
  }
};

// What a trigger in the open graph hands the run it starts besides the
// event's values, which are what the run's record shows: a caller waiting for
// its answer, a message with its attachments. The trigger in the run's
// instance reads it from PhGraphRun::handoff.
class PH_API PhGraphRunHandoff {
public:
  virtual ~PhGraphRunHandoff();
  // As the run is over, also one that never began (refused, the graph
  // unreadable, the server stopping): what nobody in it did is done here.
  virtual void ended(const PhGraphRunInfo & /*info*/) {}
};
