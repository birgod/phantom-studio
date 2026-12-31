#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhGeometry.hpp"
#include "core/PhRef.hpp"
#include "graph/run/PhGraphParts.hpp"
#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <chrono>
#include <cstddef>
#include <cstdint>
#include <functional>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class PhMesh3d;
class PhResource;
struct PhDistanceField;
struct PhGeometrySolidBox;
struct PhSplineShape3d;

// Works out what a geometry graph comes to, on nodes of its own: the graph may
// be open meanwhile. It begins at the end and asks back from there, so what
// leads nowhere costs nothing, and it keeps what each node made: after a change
// only the nodes it goes through make theirs again.
//
// One for each user of a graph. Any thread, one call at a time.
class PH_API PhGeometryMaker {
public:
  using Model = std::shared_ptr<const PhInlinedGraph>;
  using Mesh = std::shared_ptr<PhMesh3d>;

  struct Request {
    // The graph; another one is another pointer.
    Model model;
    // By the names its Graph Input declares: those left out are as declared.
    std::map<std::string, PhVariant> values;
    // What a Mesh Input gives; not to change while this goes on.
    Mesh mesh;
    // What a Spline Input gives.
    std::shared_ptr<const PhSplineShape3d> spline;
    // What a Solid to Mesh goes by: the graph's solid, measured where the last
    // Result::solid says.
    std::shared_ptr<const PhDistanceField> solid;
    double time = 0.0;
    // The id of the node to show, rather than what the graph comes to.
    std::string show;
    // Points that nothing is on yet are little balls in the mesh, to be seen.
    bool showsPoints = false;
    // Asked between nodes: true, and nothing comes of it.
    std::function<bool()> isStopped;
  };

  // How a node did.
  struct Report {
    PhDiagnostic said;
    size_t points = 0;
    size_t faces = 0;
    size_t copies = 0;
    double milliseconds = 0.0; // the last time it was made
    bool isKept = false;       // from then, and not made now
  };
  struct Result {
    // Null when it could not be made; `status` says why.
    PhGeometry::Ref geometry;
    // To draw; null as that is, and without vertices when there is nothing.
    Mesh mesh;
    PhDiagnostic status;
    // Of those it went through, by their ids in the graph. What goes wrong
    // within a part is said at the node that is the part.
    std::map<std::string, Report> nodes;
    // Which of them the geometry is of.
    std::string shown;
    // Another moment may give another one; so may another mesh or spline.
    bool usesTime = false;
    bool readsMesh = false;
    bool readsSpline = false;
    // Where the graph's solid has to be measured for it; null when it has no
    // need of that.
    std::shared_ptr<const PhGeometrySolidBox> solid;
    // What it read of the project, and which version of it.
    std::vector<std::pair<PhRef<PhResource>, uint64_t>> resources;
    bool isStopped = false;
  };

  PhGeometryMaker();
  ~PhGeometryMaker();
  PhGeometryMaker(const PhGeometryMaker &) = delete;
  PhGeometryMaker &operator=(const PhGeometryMaker &) = delete;

  Result make(const Request &request);

  // How much it keeps, and the most it may: what was not used for the longest
  // goes first.
  size_t keptBytes() const;
  static constexpr size_t kMostKept = 256u << 20;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

// One of those at work on the loading threads, for whoever cannot wait for it.
// Asked again before it is done, it goes on, and then with the last that was
// asked for; those between are skipped.
class PH_API PhGeometryRun {
public:
  PhGeometryRun();
  // What is under way ends by itself, and nothing hears of it.
  ~PhGeometryRun();
  PhGeometryRun(const PhGeometryRun &) = delete;
  PhGeometryRun &operator=(const PhGeometryRun &) = delete;

  void ask(PhGeometryMaker::Request request);
  // What has been made since the last time.
  std::optional<PhGeometryMaker::Result> take();
  // Whether something is under way.
  bool isBusy() const;
  // Whether there is something to come, or to take.
  bool isPending() const;
  // Until nothing is under way, at most `timeout`. True when nothing is.
  bool wait(std::chrono::milliseconds timeout) const;

private:
  struct Work;
  static void run(const std::shared_ptr<Work> &work);
  std::shared_ptr<Work> _work;
};
