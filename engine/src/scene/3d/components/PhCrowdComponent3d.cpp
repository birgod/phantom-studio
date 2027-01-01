#include "scene/3d/components/PhCrowdComponent3d.hpp"

#include "core/PhHash.hpp"
#include "core/PhString.hpp"
#include "kinematics/PhCrowdWalk.hpp"
#include "kinematics/PhWalkGround.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/3d/PhMesh3dResource.hpp"
#include "resource/animation/PhAnimationResource.hpp"
#include "scene/3d/PhNode3d.hpp"
#include "scene/3d/components/PhMeshComponent3d.hpp"
#include "scene/3d/components/PhMeshCopiesComponent3d.hpp"
#include "scene/PhSceneMeta.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <limits>
#include <numbers>
#include <span>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

namespace {

// Steps longer than this are taken in several.
constexpr double kStep = 1.0 / 30.0;
// What is in the way is looked at anew no more often than this, in seconds.
constexpr double kLook = 0.25;
// Places they roam between.
constexpr uint32_t kHaunts = 12;
// As they walk where no clip says.
constexpr float kWalk = 1.4f, kRun = 4.0f; // metres a second
enum Role { Idle, Walk, Run, Roles };

// A number from 0 to 1 that is one's own, another for each `use`.
double drawn(int seed, uint32_t number, uint32_t use) {
  uint64_t state = (uint64_t(static_cast<uint32_t>(seed)) << 32 | number) +
                   0x9e3779b97f4a7c15ull * (uint64_t(use) + 1);
  state = (state ^ state >> 30) * 0xbf58476d1ce4e5b9ull;
  state = (state ^ state >> 27) * 0x94d049bb133111ebull;
  return static_cast<double>((state ^ state >> 31) >> 11) * 0x1.0p-53;
}
uint32_t drawnOf(int seed, uint32_t number, uint32_t use, size_t count) {
  return std::min(static_cast<uint32_t>(drawn(seed, number, use) *
                                        static_cast<double>(count)),
                  static_cast<uint32_t>(count - 1));
}

PhVector3f originOf(const PhNode3d &node) {
  const PhMatrix4f world = node.worldMatrix();
  return {world(0, 3), world(1, 3), world(2, 3)};
}

// Each child of a node, or the node itself.
std::vector<const PhNode3d *> eachOf(const PhNode3d *node) {
  std::vector<const PhNode3d *> all;
  if (!node)
    return all;
  for (size_t i = 0; i < node->childCount(); ++i)
    if (const PhNode3d *child = node->getChild(i); child && child->isActive())
      all.push_back(child);
  if (all.empty())
    all.push_back(node);
  return all;
}

// All the meshes in and under it.
template <typename F> void eachMesh(const PhNode3d *node, const F &use) {
  if (!node || !node->isActive())
    return;
  if (const auto *shape = node->getEnabledComponent<PhMeshComponent3d>())
    if (const auto *drawn = shape->drawnMesh())
      use(*node, *drawn);
  for (size_t i = 0; i < node->childCount(); ++i)
    eachMesh(node->getChild(i), use);
}
uint64_t signatureOf(const PhNode3d *node) {
  uint64_t signature = 0;
  eachMesh(node, [&](const PhNode3d &at, const PhMesh3dResource &mesh) {
    PhHash::combine(signature, reinterpret_cast<uintptr_t>(mesh.mesh().get()));
    PhHash::combine(signature, mesh.version());
    PhHash::combineFloats(signature, at.worldMatrix().data(), 16);
  });
  return signature;
}
std::vector<PhWalkGround::Triangle> trianglesOf(const PhNode3d *node) {
  std::vector<PhWalkGround::Triangle> triangles;
  eachMesh(node, [&](const PhNode3d &at, const PhMesh3dResource &resource) {
    const auto mesh = resource.mesh();
    if (!mesh || mesh->topology() != PhMesh3d::Topology::Triangles ||
        mesh->vertexCount() == 0)
      return;
    const Eigen::Affine3f world(at.worldMatrix().toEigen());
    const auto *vertices =
        reinterpret_cast<const PhMesh3d::Vertex *>(mesh->vertexData().data());
    std::vector<PhVector3f> placed(mesh->vertexCount());
    for (size_t i = 0; i < placed.size(); ++i)
      placed[i] =
          PhVector3f(Eigen::Vector3f(world * vertices[i].position.toEigen()));
    const auto *indices =
        reinterpret_cast<const uint32_t *>(mesh->indexData().data());
    const uint32_t count =
        mesh->indexCount() > 0 ? mesh->indexCount() : mesh->vertexCount();
    const auto add = [&](uint32_t first, uint32_t some, int64_t offset) {
      for (uint32_t i = first; i + 2 < first + some && i + 2 < count; i += 3) {
        size_t corner[3];
        for (uint32_t k = 0; k < 3; ++k)
          corner[k] = size_t(
              (mesh->indexCount() > 0 ? int64_t(indices[i + k]) : i + k) +
              offset);
        if (std::ranges::all_of(corner,
                                [&](size_t at) { return at < placed.size(); }))
          triangles.push_back(
              {placed[corner[0]], placed[corner[1]], placed[corner[2]]});
      }
    };
    if (mesh->subMeshes().empty())
      add(0, count, 0);
    for (const auto &part : mesh->subMeshes())
      add(part.firstIndex, part.indexCount, part.vertexOffset);
  });
  return triangles;
}

bool says(std::string_view name, std::string_view word) {
  return PhString::toLower(name).find(word) != std::string::npos;
}

float positive(float value) {
  return std::isfinite(value) ? std::max(value, 0.0f) : 0.0f;
}

} // namespace

struct PhCrowdComponent3d::Impl {
  PhRef<PhNode3d> goals, ground, obstacles, avoided;
  PhCrowdArrival arrival = PhCrowdArrival::GoOn;
  float avoidDistance = 1.0f;
  PhVector2f speed{1.1f, 1.6f};
  float radius = 0.3f;
  PhCrowdFront front = PhCrowdFront::MinusZ;
  int seed = 0;
  std::shared_ptr<PhAnimationResource> clips[Roles];
  float walkSpeed = 0.0f, runSpeed = 0.0f;

  // ── While it plays ─────────────────────────────────────────────────────────
  // What one has besides what walks (PhWalker).
  struct Self {
    Eigen::Matrix3f shape = Eigen::Matrix3f::Identity(); // looking to +Z
    float color[4]{1.0f, 1.0f, 1.0f, 1.0f};
    float size = 1.0f;
    PhVector2f began{0.0f, 0.0f};
    float beganHeading = 0.0f;
    uint32_t goal = 0;
    uint32_t came = 0;   // how often it came to one
    double stood = 0.0;  // seconds since it came to where it is
    float pace = 0.0f;   // how fast it goes, as its legs show it
    double stride = 0.0; // steps taken, in rounds of the clip
    double idled = 0.0;
    // It is elsewhere than a moment ago, without having gone there: out of
    // sight for one picture, for nothing to blur the way between.
    bool isPut = false;
  };
  std::vector<PhWalker> walkers;
  std::vector<Self> selves;
  std::shared_ptr<const std::vector<PhMeshCopy>> moved;
  bool isBegun = false;

  struct Goal {
    PhVector2f at{0.0f, 0.0f};
    std::shared_ptr<const PhWalkGround::Way> way;
    bool isNew = true; // it is elsewhere than its way leads
    int there = 0;     // how many stand about it
  };
  std::vector<Goal> ends;
  std::shared_ptr<const PhWalkGround> land;
  uint64_t landOf = 0;
  double sinceLook = 0.0;
  std::vector<PhVector2f> strangersWere;
  float level = 0.0f; // how high the ground is without one
  std::vector<PhPosedClip> posed;

  bool begin(const PhMeshCopiesComponent3d &copies);
  void look(bool isNew);
  void findWays(size_t most);
  void choose(uint32_t i, bool isFirst);
  void step(float seconds, std::span<const PhCrowdStranger> strangers);
  void show();
  float stride(float pace, std::span<const PhPosedClip> clips) const;
  float natural(Role role, std::span<const PhPosedClip> clips) const {
    const float told = role == Run ? runSpeed : walkSpeed;
    if (told > 0.0f)
      return told;
    const float its = clips.size() > size_t(role) ? clips[role].speed : 0.0f;
    return its > 0.0f ? its : role == Run ? kRun : kWalk;
  }
};

// Takes them from where they stand; false before that is known.
bool PhCrowdComponent3d::Impl::begin(const PhMeshCopiesComponent3d &copies) {
  const auto &places = copies.places();
  if (!places.areKnown || places.copies.empty())
    return false;
  walkers.assign(places.copies.size(), {});
  selves.assign(places.copies.size(), {});
  for (uint32_t i = 0; i < walkers.size(); ++i) {
    const PhMeshCopy &copy = places.copies[i];
    PhWalker &walker = walkers[i];
    Self &self = selves[i];
    Eigen::Matrix3f linear;
    for (int row = 0; row < 3; ++row)
      for (int column = 0; column < 3; ++column)
        linear(row, column) = copy.rows[row * 4 + column];
    const Eigen::Vector3f looks =
        linear.col(2) * (front == PhCrowdFront::MinusZ ? -1.0f : 1.0f);
    walker.heading = std::atan2(looks.x(), looks.z()); // 0 for no direction
    self.shape =
        Eigen::AngleAxisf(-walker.heading, Eigen::Vector3f::UnitY()) * linear;
    self.size = std::cbrt(std::abs(linear.determinant()));
    std::copy_n(copy.color, 4, self.color);
    walker.at = PhVector2f(copy.rows[3], copy.rows[11]);
    walker.radius = std::max(radius, 0.05f);
    walker.speed =
        positive(std::lerp(speed.x(), speed.y(), float(drawn(seed, i, 0))));
    self.idled = drawn(seed, i, 1) * 10.0;
    self.stride = drawn(seed, i, 2);
  }
  look(true);
  for (uint32_t i = 0; i < walkers.size(); ++i) {
    if (const auto free = land->nearestFree(walkers[i].at))
      walkers[i].at = *free;
    selves[i].began = walkers[i].at;
    selves[i].beganHeading = walkers[i].heading;
    choose(i, true);
  }
  return true;
}

// At the land as it is now, and at where the goals are.
void PhCrowdComponent3d::Impl::look(bool isNew) {
  uint64_t of = signatureOf(ground.get());
  PhHash::combine(of, signatureOf(obstacles.get()));
  const auto nodes = eachOf(goals.get());
  if (isNew || of != landOf) {
    landOf = of;
    PhVector3f low(std::numeric_limits<float>::max(), 0.0f,
                   std::numeric_limits<float>::max());
    PhVector3f high = -low;
    const auto take = [&](float x, float z) {
      low = {std::min(low.x(), x), 0.0f, std::min(low.z(), z)};
      high = {std::max(high.x(), x), 0.0f, std::max(high.z(), z)};
    };
    for (const PhWalker &each : walkers)
      take(each.at.x(), each.at.y());
    for (const Self &each : selves)
      if (isBegun)
        take(each.began.x(), each.began.y());
    for (const PhNode3d *node : nodes)
      take(originOf(*node).x(), originOf(*node).z());
    // Without a floor as high as they stand now.
    low.y() = high.y() = level;
    PhWalkGround::Settings settings;
    settings.radius = std::max(radius, 0.05f);
    land = std::make_shared<PhWalkGround>(trianglesOf(ground.get()),
                                          trianglesOf(obstacles.get()), low,
                                          high, settings);
    for (Goal &end : ends)
      end.way.reset();
    for (PhWalker &each : walkers)
      each.way = nullptr;
  }
  if (!nodes.empty()) {
    ends.resize(nodes.size());
    for (size_t i = 0; i < nodes.size(); ++i) {
      const PhVector3f at = originOf(*nodes[i]);
      const PhVector2f on(at.x(), at.z());
      if (ends[i].way && (ends[i].at - on).norm() < land->cell() * 0.5f)
        continue;
      ends[i].at = on;
      ends[i].isNew = true;
    }
  } else if (ends.size() != kHaunts) {
    ends.assign(kHaunts, {});
    for (uint32_t i = 0; i < kHaunts; ++i)
      if (land->freeCells() > 0)
        ends[i].at = land->freePlace(
            drawnOf(seed, 0x80000000u + i, 3, land->freeCells()));
  }
}

// Works out up to `most` of the ways that are still wanting: each takes
// milliseconds.
void PhCrowdComponent3d::Impl::findWays(size_t most) {
  for (size_t i = 0; i < ends.size() && most > 0; ++i) {
    Goal &end = ends[i];
    if (end.way && !end.isNew)
      continue;
    end.way = land->wayTo(end.at);
    end.isNew = false;
    --most;
    // Who stood about it goes after it.
    for (size_t k = 0; k < walkers.size(); ++k)
      if (selves[k].goal == i && walkers[k].isThere &&
          end.way->distance(walkers[k].at) > walkers[k].arrive * 1.5f)
        walkers[k].isThere = false;
  }
}

void PhCrowdComponent3d::Impl::choose(uint32_t i, bool isFirst) {
  Self &self = selves[i];
  const auto count = static_cast<uint32_t>(ends.size());
  if (count == 0)
    return;
  const uint32_t use = 4 + self.came;
  if (isFirst || count < 2)
    self.goal = drawnOf(seed, i, use, count);
  else // another than that where it is
    self.goal = (self.goal + 1 + drawnOf(seed, i, use, count - 1)) % count;
  walkers[i].isThere = false;
  self.stood = 0.0;
}

void PhCrowdComponent3d::Impl::step(
    float seconds, std::span<const PhCrowdStranger> strangers) {
  for (Goal &end : ends)
    end.there = 0;
  for (size_t i = 0; i < walkers.size(); ++i)
    ends[selves[i].goal].there += walkers[i].isThere ? 1 : 0;
  for (size_t i = 0; i < walkers.size(); ++i) {
    const Goal &end = ends[selves[i].goal];
    walkers[i].way = end.way.get();
    // The more there are already, the further out they stand.
    walkers[i].arrive = std::max(walkers[i].radius * 1.5f, land->cell()) +
                        walkers[i].radius * 1.3f * std::sqrt(float(end.there));
  }
  const PhCrowdSettings settings;
  phWalkCrowd(walkers, strangers, *land, settings, seconds);
  for (uint32_t i = 0; i < walkers.size(); ++i) {
    PhWalker &walker = walkers[i];
    Self &self = selves[i];
    const float pace = walker.velocity.norm();
    self.pace += (pace - self.pace) * std::min(seconds * 8.0f, 1.0f);
    self.idled += seconds;
    self.stride +=
        stride(self.pace / std::max(self.size, 1e-3f), posed) * seconds;
    if (!walker.isThere)
      continue;
    self.stood += seconds;
    if (arrival == PhCrowdArrival::Stay)
      continue;
    if (arrival == PhCrowdArrival::StartAgain) {
      ++self.came;
      walker.at = self.began;
      walker.heading = self.beganHeading;
      walker.velocity = PhVector2f(0.0f, 0.0f);
      self.pace = 0.0f;
      self.isPut = true;
      choose(i, true);
    } else if (ends.size() > 1 &&
               self.stood > drawn(seed, i, 1000 + self.came) * 3.0) {
      // Not all at once, as people do.
      ++self.came;
      choose(i, false);
    }
  }
}

void PhCrowdComponent3d::Impl::show() {
  auto copies = std::make_shared<std::vector<PhMeshCopy>>(walkers.size());
  for (size_t i = 0; i < walkers.size(); ++i) {
    PhMeshCopy &copy = (*copies)[i];
    if (std::exchange(selves[i].isPut, false))
      continue;
    const Eigen::Matrix3f linear =
        Eigen::AngleAxisf(walkers[i].heading, Eigen::Vector3f::UnitY()) *
        selves[i].shape;
    for (int row = 0; row < 3; ++row)
      for (int column = 0; column < 3; ++column)
        copy.rows[row * 4 + column] = linear(row, column);
    copy.rows[3] = walkers[i].at.x();
    copy.rows[7] = land->heightAt(walkers[i].at.x(), walkers[i].at.y());
    copy.rows[11] = walkers[i].at.y();
    std::copy_n(selves[i].color, 4, copy.color);
  }
  moved = std::move(copies);
}

// How many rounds of the clip one takes a second that goes so fast: as long
// steps as the clip has, and between the walk and the run as they lie.
float PhCrowdComponent3d::Impl::stride(
    float pace, std::span<const PhPosedClip> clips) const {
  const auto has = [&](Role role) {
    return clips.size() > size_t(role) && clips[role].isThere &&
           clips[role].length > 0.0;
  };
  const float walks = natural(Walk, clips), runs = natural(Run, clips);
  const float walk = has(Walk) ? walks * float(clips[Walk].length) : 0.0f;
  const float run = has(Run) ? runs * float(clips[Run].length) : 0.0f;
  float round = walk > 0.0f ? walk : run;
  if (walk > 0.0f && run > 0.0f && runs > walks)
    round = std::lerp(walk, run,
                      std::clamp((pace - walks) / (runs - walks), 0.0f, 1.0f));
  return round > 0.0f ? pace / round : 0.0f;
}

PhCrowdComponent3d::PhCrowdComponent3d() : _impl(std::make_unique<Impl>()) {}
PhCrowdComponent3d::~PhCrowdComponent3d() = default;

#define PH_CROWD_NODE(Getter, Setter, Member)                                  \
  PhRef<PhNode3d> PhCrowdComponent3d::Getter() const { return _impl->Member; } \
  void PhCrowdComponent3d::Setter(PhRef<PhNode3d> node) {                      \
    if (_impl->Member.get() == node.get())                                     \
      return;                                                                  \
    _impl->Member = std::move(node);                                           \
    _impl->sinceLook = kLook;                                                  \
    notifyPropertyChanged(#Member);                                            \
  }
PH_CROWD_NODE(goals, setGoals, goals)
PH_CROWD_NODE(ground, setGround, ground)
PH_CROWD_NODE(obstacles, setObstacles, obstacles)
PH_CROWD_NODE(avoided, setAvoided, avoided)
#undef PH_CROWD_NODE

PhCrowdArrival PhCrowdComponent3d::arrival() const { return _impl->arrival; }
void PhCrowdComponent3d::setArrival(PhCrowdArrival arrival) {
  if (_impl->arrival == arrival)
    return;
  _impl->arrival = arrival;
  notifyPropertyChanged("arrival");
}

float PhCrowdComponent3d::avoidDistance() const { return _impl->avoidDistance; }
void PhCrowdComponent3d::setAvoidDistance(float metres) {
  metres = positive(metres);
  if (_impl->avoidDistance == metres)
    return;
  _impl->avoidDistance = metres;
  notifyPropertyChanged("avoidDistance");
}

PhVector2f PhCrowdComponent3d::speed() const { return _impl->speed; }
void PhCrowdComponent3d::setSpeed(const PhVector2f &range) {
  const PhVector2f speed(positive(range.x()), positive(range.y()));
  if (_impl->speed == speed)
    return;
  _impl->speed = speed;
  for (uint32_t i = 0; i < _impl->walkers.size(); ++i)
    _impl->walkers[i].speed =
        std::lerp(speed.x(), speed.y(), float(drawn(_impl->seed, i, 0)));
  notifyPropertyChanged("speed");
}

float PhCrowdComponent3d::radius() const { return _impl->radius; }
void PhCrowdComponent3d::setRadius(float metres) {
  metres = positive(metres);
  if (_impl->radius == metres)
    return;
  _impl->radius = metres;
  for (PhWalker &each : _impl->walkers)
    each.radius = std::max(metres, 0.05f);
  notifyPropertyChanged("radius");
}

PhCrowdFront PhCrowdComponent3d::front() const { return _impl->front; }
void PhCrowdComponent3d::setFront(PhCrowdFront front) {
  if (_impl->front == front)
    return;
  _impl->front = front;
  // Those on their way go on, turned about.
  for (Impl::Self &each : _impl->selves)
    each.shape = Eigen::Vector3f(-1.0f, 1.0f, -1.0f).asDiagonal() *
                 Eigen::Matrix3f(each.shape);
  notifyPropertyChanged("front");
}

int PhCrowdComponent3d::seed() const { return _impl->seed; }
void PhCrowdComponent3d::setSeed(int seed) {
  if (_impl->seed == seed)
    return;
  _impl->seed = seed;
  notifyPropertyChanged("seed");
}

#define PH_CROWD_CLIP(Getter, Setter, Which)                                   \
  PhRef<PhAnimationResource> PhCrowdComponent3d::Getter() const {              \
    return PhRef<PhAnimationResource>(_impl->clips[Which]);                    \
  }                                                                            \
  void PhCrowdComponent3d::Setter(PhRef<PhAnimationResource> clip) {           \
    if (_impl->clips[Which] == clip.shared())                                  \
      return;                                                                  \
    _impl->clips[Which] = clip.shared();                                       \
    notifyPropertyChanged(#Getter);                                            \
  }
PH_CROWD_CLIP(idle, setIdle, Idle)
PH_CROWD_CLIP(walk, setWalk, Walk)
PH_CROWD_CLIP(run, setRun, Run)
#undef PH_CROWD_CLIP

float PhCrowdComponent3d::walkSpeed() const { return _impl->walkSpeed; }
void PhCrowdComponent3d::setWalkSpeed(float metresPerSecond) {
  metresPerSecond = positive(metresPerSecond);
  if (_impl->walkSpeed == metresPerSecond)
    return;
  _impl->walkSpeed = metresPerSecond;
  notifyPropertyChanged("walkSpeed");
}
float PhCrowdComponent3d::runSpeed() const { return _impl->runSpeed; }
void PhCrowdComponent3d::setRunSpeed(float metresPerSecond) {
  metresPerSecond = positive(metresPerSecond);
  if (_impl->runSpeed == metresPerSecond)
    return;
  _impl->runSpeed = metresPerSecond;
  notifyPropertyChanged("runSpeed");
}

void PhCrowdComponent3d::startAgain() { _impl->isBegun = false; }

int PhCrowdComponent3d::count() const {
  return static_cast<int>(_impl->walkers.size());
}
int PhCrowdComponent3d::arrived() const {
  return static_cast<int>(
      std::ranges::count_if(_impl->walkers, &PhWalker::isThere));
}
std::vector<PhVector3f> PhCrowdComponent3d::places() const {
  std::vector<PhVector3f> places;
  for (const PhWalker &each : _impl->walkers)
    places.emplace_back(
        each.at.x(),
        _impl->land ? _impl->land->heightAt(each.at.x(), each.at.y()) : 0.0f,
        each.at.y());
  return places;
}
std::vector<float> PhCrowdComponent3d::speeds() const {
  std::vector<float> speeds;
  for (const PhWalker &each : _impl->walkers)
    speeds.push_back(each.velocity.norm());
  return speeds;
}

PhDiagnostic PhCrowdComponent3d::status() const {
  const Impl &d = *_impl;
  const auto *copies =
      node() ? node()->getEnabledComponent<PhMeshCopiesComponent3d>() : nullptr;
  if (!copies)
    return PhDiagnostic::info("Add a Mesh Copies beside it.");
  if (copies->settings().isOnSource())
    return PhDiagnostic::warning(
        "Copies on a surface, on points and on particles cannot walk: choose "
        "another Layout.");
  if (d.walkers.empty())
    return PhDiagnostic::info("They walk while the scene plays.");
  if (d.land && d.land->freeCells() == 0)
    return PhDiagnostic::warning(
        "There is nowhere to walk: the ground is too steep, or the obstacles "
        "cover it.");
  const std::string walking =
      std::format("{} walk, {} stand where they wanted to.",
                  d.walkers.size() - size_t(arrived()), arrived());
  switch (copies->posing()) {
  case PhCopyPosing::NoClips:
    return PhDiagnostic::info(walking +
                              " Choose the clips for them to move their legs.");
  case PhCopyPosing::NothingMoves:
    return PhDiagnostic::warning(walking +
                                 " The clips move nothing the models have.");
  case PhCopyPosing::Failed:
    return PhDiagnostic::error(walking + " The GPU could not bend them.");
  default:
    return PhDiagnostic::ok(walking);
  }
}

std::vector<PhCopyPoser3d::Clip>
PhCrowdComponent3d::clipsFor(const std::vector<Named> &ofTheModel) const {
  static constexpr std::string_view kWords[Roles][3] = {
      {"idle", "stand", "wait"},
      {"walk", "walk", "walk"},
      {"run", "jog", "sprint"}};
  std::vector<Clip> clips(Roles);
  for (int role = 0; role < Roles; ++role) {
    if (const auto &told = _impl->clips[role]) {
      if (!told->isLoaded())
        told->load();
      if (auto all = told->allClips(); !all.empty())
        clips[role] = all.front();
      continue;
    }
    for (const std::string_view word : kWords[role])
      for (const Named &own : ofTheModel)
        if (!clips[role] && says(own.name, word))
          clips[role] = own.clip;
  }
  return clips;
}

PhPoseMix PhCrowdComponent3d::mixOf(uint32_t number,
                                    std::span<const PhPosedClip> clips) const {
  const Impl &d = *_impl;
  PhPoseMix mix{};
  if (clips.size() < Roles)
    return mix;
  const auto has = [&](Role role) { return clips[role].isThere; };
  const bool isKnown = number < d.selves.size();
  const float pace =
      isKnown ? d.selves[number].pace / std::max(d.selves[number].size, 1e-3f)
              : 0.0f;
  const double idled =
      isKnown ? d.selves[number].idled : drawn(d.seed, number, 1) * 10.0;
  const double stride =
      isKnown ? d.selves[number].stride : drawn(d.seed, number, 2);
  // Standing until it goes, then the walk, and then more and more the run.
  const float walks = d.natural(Walk, clips), runs = d.natural(Run, clips);
  const float goes = std::clamp(
      pace / std::max((has(Walk) ? walks : runs) * 0.35f, 1e-3f), 0.0f, 1.0f);
  const float moving = goes * goes * (3.0f - 2.0f * goes);
  float running = 0.0f;
  if (!has(Walk))
    running = 1.0f;
  else if (has(Run) && runs > walks)
    running = std::clamp((pace - walks) / (runs - walks), 0.0f, 1.0f);
  const auto play = [&](Role role, double rounds, float weight) {
    const double length = clips[role].length;
    mix[role] = {static_cast<uint32_t>(role),
                 (rounds - std::floor(rounds)) * length,
                 has(role) ? weight : 0.0f};
  };
  const double idle = clips[Idle].length;
  play(Idle, idle > 0.0 ? idled / idle : 0.0, 1.0f - moving);
  // Without one to stand in, they stand as they step.
  const float legs = has(Idle) ? moving : 1.0f;
  play(Walk, stride, legs * (1.0f - running));
  play(Run, stride, legs * running);
  return mix;
}

std::shared_ptr<const std::vector<PhMeshCopy>>
PhCrowdComponent3d::moved() const {
  return _impl->moved;
}

void PhCrowdComponent3d::onStart() {
  PhComponent3d::onStart();
  _impl->isBegun = false;
}

void PhCrowdComponent3d::onUpdate(double deltaTime) {
  PhComponent3d::onUpdate(deltaTime);
  Impl &d = *_impl;
  const auto *copies =
      node() ? node()->getEnabledComponent<PhMeshCopiesComponent3d>() : nullptr;
  if (!copies)
    return;
  // Others than there were: they all begin anew.
  if (d.isBegun && copies->places().areKnown &&
      copies->places().copies.size() != d.walkers.size())
    d.isBegun = false;
  if (!d.isBegun) {
    d.ends.clear();
    d.strangersWere.clear();
    d.sinceLook = 0.0;
    d.level = originOf(*node()).y();
    d.isBegun = d.begin(*copies);
    if (!d.isBegun) {
      d.walkers.clear();
      d.selves.clear();
      d.moved.reset();
      return;
    }
  }
  d.sinceLook += deltaTime;
  if (d.sinceLook >= kLook) {
    d.sinceLook = 0.0;
    d.look(false);
  }
  d.findWays(2);
  d.posed = copies->posedClips();

  std::vector<PhCrowdStranger> strangers;
  const auto others = eachOf(d.avoided.get());
  const bool wereThere = d.strangersWere.size() == others.size();
  for (size_t i = 0; i < others.size(); ++i) {
    const PhVector3f at = originOf(*others[i]);
    PhCrowdStranger stranger{{at.x(), at.z()}, {0.0f, 0.0f}, d.avoidDistance};
    if (wereThere && deltaTime > 1e-6)
      stranger.velocity =
          (stranger.at - d.strangersWere[i]) / static_cast<float>(deltaTime);
    // One that is put elsewhere does not run.
    if (stranger.velocity.norm() > 15.0f)
      stranger.velocity = PhVector2f(0.0f, 0.0f);
    strangers.push_back(stranger);
  }
  d.strangersWere.clear();
  for (const PhCrowdStranger &each : strangers)
    d.strangersWere.push_back(each.at);

  // After a long pause they go on, rather than make up for it.
  const double seconds = std::clamp(deltaTime, 0.0, 0.5);
  const int steps =
      std::max(1, static_cast<int>(std::ceil(seconds / kStep - 1e-6)));
  if (seconds > 0.0)
    for (int i = 0; i < steps; ++i)
      d.step(static_cast<float>(seconds / steps), strangers);
  d.show();
}

void PhCrowdComponent3d::onStop() {
  Impl &d = *_impl;
  d.isBegun = false;
  d.walkers.clear();
  d.selves.clear();
  d.ends.clear();
  d.land.reset();
  d.moved.reset();
  d.posed.clear();
  PhComponent3d::onStop();
}

PH_REGISTRATION {
  using C = PhCrowdComponent3d;
  PhEnum<PhCrowdArrival>("CrowdArrival")
      .module("Scene3d")
      .value("GoOn", PhCrowdArrival::GoOn)
      .value("Stay", PhCrowdArrival::Stay)
      .value("StartAgain", PhCrowdArrival::StartAgain);

  PhEnum<PhCrowdFront>("CrowdFront")
      .module("Scene3d")
      .value("MinusZ", PhCrowdFront::MinusZ)
      .value("PlusZ", PhCrowdFront::PlusZ);

  PhType<C>("CrowdComponent3d")
      .module("Scene3d")
      .constructor<>()
      .base<PhComponent3d>()
      .typeMeta(PhMeta::PresetCategory, "Geometry")
      .typeMeta(PhMeta::RequiresComponents, "MeshCopiesComponent3d")
      .typeMeta(PhMeta::Unique)
      .typeMeta(PhMeta::Description,
                "Has the copies of the Mesh Copies beside it walk about while "
                "the scene plays: to goals, round what is in the way and round "
                "each other. Each stands, walks or runs as fast as it goes.")
      .readOnlyProperty("status", &C::status)
      .meta(PhMeta::Transient)
      .property("goals", &C::goals, &C::setGoals)
      .meta(PhMeta::Description,
            "Where they go: each child of this node is a place, or the node "
            "itself. With none they roam about the ground.")
      .property("arrival", &C::arrival, &C::setArrival)
      .meta(PhMeta::Description,
            "What each does where it came to: go on to another, stay there, or "
            "begin once more from where it stood first.")
      .property("ground", &C::ground, &C::setGround)
      .meta(PhMeta::Description,
            "What they walk on: the meshes in and under this node, seen from "
            "above. They keep off what is steeper than 45°. With none it is "
            "flat, as high as this node.")
      .property("obstacles", &C::obstacles, &C::setObstacles)
      .meta(PhMeta::Description,
            "What they walk round: the meshes in and under this node. Moved, "
            "they find another way.")
      .property("avoided", &C::avoided, &C::setAvoided)
      .meta(PhMeta::Label, "Keep Away From")
      .meta(PhMeta::Description,
            "Whom they make room for as it goes: each child of this node, or "
            "the node itself. A tracked person, say.")
      .property("avoidDistance", &C::avoidDistance, &C::setAvoidDistance)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description, "How much room they make for it.")
      .property("speed", &C::speed, &C::setSpeed)
      .meta(PhMeta::Unit, "m/s")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.1)
      .meta(PhMeta::Description,
            "How fast each likes to go: its own between the two. About 1.4 is "
            "a walk, from 3 on they run.")
      .property("radius", &C::radius, &C::setRadius)
      .meta(PhMeta::Unit, "m")
      .meta(PhMeta::Min, 0.05)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "Half of how wide each is: how near they come to each other and to "
            "what is in the way.")
      .property("idle", &C::idle, &C::setIdle)
      .meta(PhMeta::Description,
            "How they stand. With none, the model's clip that is called so; "
            "the same goes for the two below.")
      .property("walk", &C::walk, &C::setWalk)
      .meta(PhMeta::Description, "How they walk.")
      .property("walkSpeed", &C::walkSpeed, &C::setWalkSpeed)
      .meta(PhMeta::Unit, "m/s")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "How fast the walk goes as it is: change it when the feet slide. 0 "
            "is as far as the clip itself goes, or 1.4 for one on the spot.")
      .property("run", &C::run, &C::setRun)
      .meta(PhMeta::Description, "How they run.")
      .property("runSpeed", &C::runSpeed, &C::setRunSpeed)
      .meta(PhMeta::Unit, "m/s")
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Step, 0.05)
      .meta(PhMeta::Description,
            "The same of the run; on the spot it is taken for 4.")
      .property("front", &C::front, &C::setFront)
      .meta(PhMeta::Label, "Models Face")
      .meta(PhMeta::Description,
            "Which way the models look as they are. Imported people and "
            "animals look to -Z; choose the other if they walk backwards.")
      .property("seed", &C::seed, &C::setSeed)
      .meta(PhMeta::Description,
            "What each draws follows from: the same seed is the same every "
            "time.")
      .readOnlyProperty("count", &C::count)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "How many there are.")
      .readOnlyProperty("arrived", &C::arrived)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description, "How many stand where they wanted to.")
      .method("startAgain", &C::startAgain)
      .meta(PhMeta::ComponentAction, "Start Again")
      .meta(PhMeta::Description, "All of them back to where they began.");
}
