#include "render/PhWaterRipples.hpp"

#include "gpu/PhGpuBuffer.hpp"
#include "gpu/PhGpuCommandBuffer.hpp"
#include "gpu/PhGpuComputePipeline.hpp"
#include "gpu/PhGpuDevice.hpp"
#include "gpu/PhGpuTexture.hpp"
#include "render/PhFieldBuffer.hpp"
#include "render/PhParticleEntries.hpp"
#include "render/PhWaterStages.hpp"
#include "render/PhWaterWaves.hpp"

#include <algorithm>
#include <cmath>
#include <cstring>
#include <initializer_list>
#include <optional>
#include <span>
#include <utility>

#include <Eigen/Dense>

namespace {

using Collider = PhParticleSystem::Collider;

// How deep what is in the water counts for: to a ripple what is below that is
// all one.
constexpr float kDeepest = 0.25f;
constexpr uint32_t kMostParts = 4;
// Of the way a ripple may go in a part at most, by which it stays stable.
constexpr float kFurthest = 0.9f;
// A ripple a metre high is less than a hair after so many times its settling.
constexpr double kStillAfter = 9.0;

// water_ripples.comp.hlsl's.
struct RippleUniform {
  uint32_t cells[2];
  float size[2];
  float cell[2];
  float reach;
  uint32_t count;
  float toWater[16];
  uint32_t layout;
  uint32_t stride;
  float passed;
  uint32_t hasWaves;
  float tiles[4];
};
static_assert(sizeof(RippleUniform) == 128);

struct StepUniform {
  float seconds;
  float pull[2];
  float speedKept;
  float heightKept;
  float foamKept;
  float part;
  float press;
  uint32_t isClosed;
  uint32_t number;
  uint32_t dropCount;
  float dropDepth;
  float dropReach;
  float dropChance;
  float margin[2];
  float drops[PhWaterRipples::MostDrops][4];
};
static_assert(sizeof(StepUniform) == 64 + 16 * PhWaterRipples::MostDrops);

using BoxesUniform =
    std::array<std::array<float, 4>, 2 * PhParticleSystem::MaxColliders>;
static_assert(sizeof(BoxesUniform) == 1024);

// Half of the box round it, in its own frame; nothing for what has no end.
std::optional<Eigen::Vector3f> reachOf(const Collider &collider) {
  using Shape = Collider::Shape;
  const Eigen::Vector3f size = collider.size.toEigen();
  switch (collider.shape) {
  case Shape::Box:
  case Shape::Ellipsoid:
    return size;
  case Shape::Capsule:
    return Eigen::Vector3f(size.x(), size.x() + size.y(), size.x());
  case Shape::Cylinder:
    return Eigen::Vector3f(size.x(), size.y(), size.x());
  case Shape::Field:
    if (collider.field)
      return collider.field->reach().toEigen();
    break;
  case Shape::Plane:
  case Shape::Heights:
    break;
  }
  return std::nullopt;
}

} // namespace

struct PhWaterRipples::Impl {
  Settings settings;
  Grid grid = gridOf(settings);
  uint64_t done = 0, goal = 0;
  std::vector<Collider> colliders, lastColliders;
  Points points;
  std::vector<Drop> drops;
  // The buffers hold something, rather than whatever the memory did.
  bool isBegun = false;
  // Steps since something last went in or out.
  uint64_t still = 0;
  bool isAwake = false;
  uint64_t lookedAt = 0; // the step the points were last looked at

  std::array<std::unique_ptr<PhGpuBuffer>, 2> states;
  size_t now = 0;
  std::unique_ptr<PhGpuBuffer> pressed, goalRoom, marks, stirs, colliderBuffer;
  PhFieldBuffer fields;
  std::unique_ptr<PhGpuTexture> shown;

  bool ensure(PhGpuDevice &device);
  bool isPushed(bool hasWaves) const;
  uint32_t countOf(BoxesUniform &boxes, std::vector<PhColliderEntry> &entries);
};

PhWaterRipples::Grid PhWaterRipples::gridOf(const Settings &settings) {
  Grid grid;
  const std::array<float, 2> size = {std::max(settings.size.x(), 0.01f),
                                     std::max(settings.size.y(), 0.01f)};
  const float cell = std::max(settings.cellSize, 0.001f);
  float turns = 0.0f;
  for (int i = 0; i < 2; ++i) {
    grid.cells[size_t(i)] = std::clamp(
        uint32_t(std::ceil(std::min(size[size_t(i)] / cell, 1e6f) - 1e-3f)), 4u,
        MostCells);
    grid.cell[i] = size[size_t(i)] / float(grid.cells[size_t(i)]);
    turns += 1.0f / (grid.cell[i] * grid.cell[i]);
  }
  // Cells of the way in a step.
  const float way =
      std::max(settings.speed, 0.0f) * float(Step) * std::sqrt(turns);
  grid.parts = std::clamp(uint32_t(std::ceil(std::min(way, 1e6f) / kFurthest)),
                          1u, kMostParts);
  grid.speed = std::min(std::max(settings.speed, 0.0f),
                        kFurthest * float(grid.parts) /
                            (float(Step) * std::sqrt(turns)));
  return grid;
}

bool PhWaterRipples::Impl::ensure(PhGpuDevice &device) {
  if (shown)
    return true;
  const size_t cells = size_t{grid.cells[0]} * grid.cells[1];
  const auto make = [&](size_t each) {
    return PhWaterStages::newBuffer(device, cells * each,
                                    PhGpuBufferType::Storage);
  };
  states = {make(16), make(16)};
  pressed = make(4);
  goalRoom = make(4);
  // Cleared by sixteen bytes.
  for (auto *each : {&marks, &stirs})
    *each = PhWaterStages::newBuffer(device, (cells + 3) / 4 * 16,
                                     PhGpuBufferType::Storage);
  if (!states[0] || !states[1] || !pressed || !goalRoom || !marks || !stirs)
    return false;
  if (!colliderBuffer) {
    auto made = device.newBuffer();
    made->setType(PhGpuBufferType::Storage);
    made->setUsage(PhGpuBufferUsage::Stream);
    made->setSize(
        uint32_t(sizeof(PhColliderEntry) * PhParticleSystem::MaxColliders));
    if (!made->create())
      return false;
    colliderBuffer = std::move(made);
  }
  isBegun = false;
  shown = PhWaterStages::newTexture(device, grid.cells[0], grid.cells[1]);
  return shown != nullptr;
}

// Whether anything may be going in or out of it.
bool PhWaterRipples::Impl::isPushed(bool hasWaves) const {
  if (!drops.empty() || points.count > 0 || settings.rain > 0.0f)
    return true;
  const bool isThere = !colliders.empty() || !lastColliders.empty();
  if (!isThere)
    return false;
  if (hasWaves || colliders.size() != lastColliders.size())
    return true;
  return !std::ranges::equal(
      colliders, lastColliders, [](const Collider &a, const Collider &b) {
        return a.id == b.id && a.shape == b.shape && a.size == b.size &&
               a.field == b.field && a.matrix == b.matrix;
      });
}

uint32_t PhWaterRipples::Impl::countOf(BoxesUniform &boxes,
                                       std::vector<PhColliderEntry> &entries) {
  std::vector<PhParticleSystem::Collider> met;
  std::vector<std::array<Eigen::Vector3f, 2>> ends;
  for (const Collider &collider : colliders) {
    const auto reach = reachOf(collider);
    if (!reach)
      continue;
    const Eigen::Matrix4f matrix = collider.matrix.toEigen();
    const Eigen::Vector3f middle = matrix.topRightCorner<3, 1>();
    const Eigen::Vector3f half =
        matrix.topLeftCorner<3, 3>().cwiseAbs() * *reach;
    if (!middle.allFinite() || !half.allFinite())
      continue;
    // Beside it, or altogether out of it.
    if (std::abs(middle.x()) - half.x() > 0.5f * settings.size.x() ||
        std::abs(middle.z()) - half.z() > 0.5f * settings.size.y())
      continue;
    met.push_back(collider);
    ends.push_back({middle - half, middle + half});
  }
  phHoldFields(fields, met, {});
  for (size_t i = 0; i < met.size() && entries.size() < boxes.size() / 2; ++i) {
    const auto entry = phEntryOf(met[i], met[i].matrix.toEigen(), fields);
    if (!entry)
      continue;
    for (size_t end = 0; end < 2; ++end)
      for (int axis = 0; axis < 3; ++axis)
        boxes[entries.size() * 2 + end][size_t(axis)] = ends[i][end][axis];
    entries.push_back(*entry);
  }
  return uint32_t(entries.size());
}

PhWaterRipples::PhWaterRipples() : _impl(std::make_unique<Impl>()) {}
PhWaterRipples::~PhWaterRipples() = default;

void PhWaterRipples::setSettings(const Settings &settings) {
  _impl->settings = settings;
  const Grid grid = gridOf(settings);
  const bool isSame =
      grid.cells == _impl->grid.cells && grid.cell == _impl->grid.cell;
  if (!isSame)
    release();
  _impl->grid = grid;
}

const PhWaterRipples::Settings &PhWaterRipples::settings() const {
  return _impl->settings;
}
const PhWaterRipples::Grid &PhWaterRipples::grid() const { return _impl->grid; }

void PhWaterRipples::moveTo(double seconds) {
  // A frame's time is a rounding short of the step it falls on.
  const auto goal = uint64_t(std::floor(std::max(seconds, 0.0) / Step + 1e-4));
  if (goal < _impl->goal)
    clear();
  _impl->goal = goal;
}

void PhWaterRipples::clear() {
  _impl->done = _impl->goal = _impl->lookedAt = 0;
  _impl->isBegun = _impl->isAwake = false;
  _impl->still = 0;
  _impl->drops.clear();
  _impl->lastColliders.clear();
}

void PhWaterRipples::setColliders(std::vector<Collider> colliders) {
  std::erase_if(colliders, [](const Collider &collider) {
    return !collider.matrix.toEigen().inverse().allFinite();
  });
  _impl->colliders = std::move(colliders);
}

void PhWaterRipples::setPoints(const Points &points) {
  _impl->points = points;
  if (!points.buffer || !(points.radius > 0.0f) ||
      !points.toWater.toEigen().allFinite())
    _impl->points = {};
}

void PhWaterRipples::add(const Drop &drop) {
  // What cannot be held is not waited for.
  if (_impl->drops.size() < MostDrops && std::isfinite(drop.at.x()) &&
      std::isfinite(drop.at.y()) && std::isfinite(drop.depth) &&
      drop.radius > 0.0f)
    _impl->drops.push_back(drop);
}

uint64_t PhWaterRipples::behind() const { return _impl->goal - _impl->done; }
bool PhWaterRipples::isCalm() const { return !_impl->isAwake; }

PhGpuTexture *PhWaterRipples::shown() const {
  return _impl->isAwake && _impl->isBegun ? _impl->shown.get() : nullptr;
}

PhGpuBuffer *PhWaterRipples::cells() const {
  return shown() ? _impl->states[_impl->now].get() : nullptr;
}
PhGpuBuffer *PhWaterRipples::stirs() const {
  return shown() ? _impl->stirs.get() : nullptr;
}

void PhWaterRipples::release() {
  clear();
  _impl->shown.reset();
  _impl->states = {};
  _impl->pressed.reset();
  _impl->goalRoom.reset();
  _impl->marks.reset();
  _impl->stirs.reset();
}

bool PhWaterRipples::prepare(PhGpuCommandBuffer &commands, uint32_t mostSteps,
                             const PhWaterWaves *waves) {
  Impl &impl = *_impl;
  if (waves && !waves->shape(0))
    waves = nullptr;
  const uint64_t due = behind();
  if (due == 0 && impl.isBegun)
    return true;
  const auto steps = uint32_t(std::min<uint64_t>(due, mostSteps));
  // A sea that nothing is in needs no grid.
  if (!impl.isBegun && !impl.isPushed(true)) {
    impl.done = impl.goal;
    return true;
  }
  if (impl.isPushed(waves != nullptr) || !impl.isBegun) {
    impl.still = 0;
    // The first look is at how things are, which stirs nothing.
    impl.isAwake = impl.isAwake || impl.isBegun || !impl.drops.empty() ||
                   impl.settings.rain > 0.0f;
  } else {
    impl.still += due;
    const double settled = double(impl.still) * Step *
                           std::max(double(impl.settings.settling), 0.05);
    if (settled > kStillAfter)
      impl.isAwake = false;
  }
  if (impl.isBegun && !impl.isAwake) {
    impl.done = impl.goal;
    return true;
  }

  const PhWaterStages *stages = PhWaterStages::get();
  PhGpuDevice *device = PhWaterStages::device();
  if (!stages || !device || !impl.ensure(*device))
    return false;
  const Settings &settings = impl.settings;
  const Grid &grid = impl.grid;
  BoxesUniform boxes{};
  std::vector<PhColliderEntry> entries;
  const uint32_t colliderCount = impl.countOf(boxes, entries);
  if (!impl.fields.upload(*device) ||
      (colliderCount > 0 &&
       !impl.colliderBuffer->update(
           PhByteArray(reinterpret_cast<const uint8_t *>(entries.data()),
                       entries.size() * sizeof(PhColliderEntry)))))
    return false;

  RippleUniform u{};
  std::ranges::copy(grid.cells, u.cells);
  u.size[0] = settings.size.x();
  u.size[1] = settings.size.y();
  u.cell[0] = grid.cell.x();
  u.cell[1] = grid.cell.y();
  u.hasWaves = waves != nullptr;
  if (waves)
    std::ranges::copy(waves->sides(), u.tiles);

  const auto run = [&](PhWaterStages::Stage stage,
                       std::initializer_list<PhGpuStorageTextureTarget> shown,
                       std::initializer_list<PhGpuBuffer *> written,
                       std::initializer_list<PhGpuBuffer *> read, uint32_t x,
                       uint32_t y, bool looksAtWaves = false,
                       const PhByteArray &more = {}) {
    if (!commands.beginComputePass(std::span(shown.begin(), shown.size()),
                                   std::span(written.begin(), written.size()),
                                   true))
      return false;
    commands.bindComputePipeline((*stages)[stage]);
    if (looksAtWaves)
      for (uint32_t i = 0; i < PhWaterWaves::Tiles; ++i)
        commands.bindComputeSampler(
            i, waves ? *waves->shape(i) : stages->none(), stages->repeating());
    if (read.size() > 0)
      commands.bindComputeStorageBuffers(0,
                                         std::span(read.begin(), read.size()));
    commands.pushComputeUniformData(0, PhWaterStages::bytesOf(u));
    if (!more.empty())
      commands.pushComputeUniformData(1, more);
    commands.dispatch(x, y);
    commands.endComputePass();
    return true;
  };
  const uint32_t across = PhWaterStages::groups(grid.cells[0],
                                                PhWaterStages::Square),
                 down = PhWaterStages::groups(grid.cells[1],
                                              PhWaterStages::Square);

  // ── What is in the water ──────────────────────────────────────────────────
  const auto clears = [&](PhGpuBuffer *buffer, uint32_t sixteens) {
    u.count = sixteens;
    return run(PhWaterStages::RipplesClear, {}, {buffer}, {},
               PhWaterStages::groups(sixteens, PhWaterStages::Line), 1);
  };
  const uint32_t cells = grid.cells[0] * grid.cells[1];
  u.reach = impl.points.radius;
  if (!clears(impl.marks.get(), (cells + 3) / 4))
    return false;
  if (const Points &points = impl.points; points.count > 0) {
    u.stride = (points.count + MostPoints - 1) / MostPoints;
    u.count = (points.count + u.stride - 1) / u.stride;
    u.layout = points.layout == PhPointLayout::Full;
    u.passed = float(double(impl.goal - impl.lookedAt) * Step);
    std::memcpy(u.toWater, points.toWater.data(), sizeof(u.toWater));
    if (!run(PhWaterStages::RipplesPoints, {}, {impl.marks.get()},
             {points.buffer},
             PhWaterStages::groups(u.count, PhWaterStages::Line), 1, true))
      return false;
  }
  impl.lookedAt = impl.goal;
  u.reach = kDeepest;
  u.count = colliderCount;
  if (!run(PhWaterStages::RipplesPress, {}, {impl.pressed.get()},
           {impl.colliderBuffer.get(), impl.fields.buffer(), impl.marks.get()},
           across, down, true, PhWaterStages::bytesOf(boxes)) ||
      !run(PhWaterStages::RipplesBlur, {}, {impl.goalRoom.get()},
           {impl.pressed.get()}, across, down))
    return false;

  // ── And what comes of it ──────────────────────────────────────────────────
  const double part = Step / grid.parts;
  const auto kept = [&](double lost) {
    return float(std::exp(-part * std::max(lost, 0.0)));
  };
  StepUniform step{};
  step.seconds = float(part);
  for (int i = 0; i < 2; ++i)
    step.pull[i] = grid.speed * grid.speed / (grid.cell[i] * grid.cell[i]);
  step.speedKept = kept(2.0 * settings.settling);
  step.heightKept = kept(0.05);
  step.foamKept = kept(1.0 / std::max(double(settings.foamLife), 0.01));
  step.isClosed = settings.closed;
  // Half: the other half makes way downwards.
  step.press = 0.5f * settings.strength;
  step.dropReach = std::max(settings.rainSize,
                            0.8f * std::max(grid.cell.x(), grid.cell.y()));
  // As much water as one of the size asked for moves.
  const float finer = settings.rainSize / step.dropReach;
  step.dropDepth =
      0.35f * settings.rainSize * finer * finer * settings.strength;
  const double chance = double(settings.rain) * grid.cell.x() * grid.cell.y();
  for (int i = 0; i < 2; ++i)
    step.margin[i] = std::max(0.08f * float(grid.cells[size_t(i)]), 4.0f);
  // Whatever the memory holds: nothing of it is kept.
  if (!impl.isBegun && (!clears(impl.states[impl.now].get(), cells) ||
                        !clears(impl.stirs.get(), (cells + 3) / 4)))
    return false;
  const uint32_t parts = std::max(steps, 1u) * grid.parts;
  const bool isFirst = !impl.isBegun;
  for (uint32_t i = 0; i < parts; ++i) {
    step.number = uint32_t(impl.goal) * grid.parts + i;
    step.part = isFirst ? 1.0f : 1.0f / float(parts - i);
    step.dropChance = steps > 0 ? float(1.0 - std::exp(-chance * part)) : 0.0f;
    StepUniform now = step;
    if (isFirst)
      now.press = 0.0f;
    if (i == 0) {
      now.dropCount = uint32_t(impl.drops.size());
      for (size_t drop = 0; drop < impl.drops.size(); ++drop) {
        const Drop &in = impl.drops[drop];
        // None smaller than the grid can have.
        const float least = 1.2f * std::max(grid.cell.x(), grid.cell.y());
        float *const to = now.drops[drop];
        to[0] = in.at.x();
        to[1] = in.at.y();
        to[2] = std::max(in.radius, least);
        to[3] = in.depth;
      }
    }
    PhGpuBuffer *const before = impl.states[impl.now].get(),
                       *const after = impl.states[1 - impl.now].get();
    if (!run(PhWaterStages::RipplesStep, {}, {after, impl.stirs.get()},
             {before, impl.goalRoom.get()}, across, down, false,
             PhWaterStages::bytesOf(now)))
      return false;
    impl.now = 1 - impl.now;
  }
  if (!run(PhWaterStages::RipplesShow, {{impl.shown.get()}}, {},
           {impl.states[impl.now].get()}, across, down))
    return false;
  commands.generateMipmaps(*impl.shown);
  impl.drops.clear();
  impl.lastColliders = impl.colliders;
  impl.isBegun = true;
  impl.done = impl.goal;
  return true;
}

std::vector<PhWaterRipples::Cell> PhWaterRipples::read() const {
  std::vector<Cell> cells;
  std::vector<uint8_t> bytes;
  const auto &state = _impl->states[_impl->now];
  if (!_impl->isBegun || !state || !state->read(bytes))
    return cells;
  cells.resize(bytes.size() / sizeof(Cell));
  std::memcpy(cells.data(), bytes.data(), cells.size() * sizeof(Cell));
  return cells;
}
