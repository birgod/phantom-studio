#include "PhLaserOutputResource.hpp"

#include <asset/PhAssetMeta.hpp>
#include <core/PhLog.hpp>
#include <network/PhEndpoint.hpp>
#include <network/PhIpAddress.hpp>
#include <reflection/PhReflection.hpp>
#include "PhEtherDream.hpp"
#include "PhIdn.hpp"
#include "PhLaserLink.hpp"
#include "PhLaserStream.hpp"

#include <algorithm>
#include <cmath>
#include <format>
#include <map>
#include <mutex>
#include <utility>

namespace {

using Clock = PhDeviceResource::Clock;
using namespace std::chrono_literals;

// Whoever draws says so many times a second. After this it is taken for gone.
constexpr auto kGone = 1s;
// Below so many pictures a second one sees the beam go round.
constexpr float kFlickers = 12.0f;

} // namespace

struct PhLaserOutputResource::Impl {
  mutable std::mutex mutex;
  PhLaserProtocol protocol = PhLaserProtocol::Simulated;
  std::string host;
  int service = 0;
  int port = 0;
  bool armed = false;
  uint64_t armings = 0, stops = 0;
  float brightness = 0.2f;
  std::vector<PhLaserZone> zones;
  float standing = 0.1f;
  PhLaserPlacement placement{.size = {0.5f, 0.5f}};
  PhVector2i wallPoint{1, 1};
  bool showsFrame = false;
  bool showsGrid = false;
  PhLaserPace pace;
  int pointRate = 20000;
  int colorDelay = 0;
  std::map<std::string, std::string> found;

  struct Drawn {
    std::shared_ptr<const PhLaserLines> lines;
    Clock::time_point at;
  };
  std::map<const void *, Drawn> drawn;
  std::shared_ptr<const PhLaserPlan> plan = std::make_shared<PhLaserPlan>();
  // One at a time makes a plan; taken before `mutex`.
  std::mutex planning;

  // As long as whoever changed the picture waits: the beam goes on meanwhile.
  void makePlan() {
    std::lock_guard one(planning);
    PhLaserLines lines;
    PhLaserPlacement where;
    PhLaserPace how;
    size_t most = 0;
    {
      std::lock_guard lock(mutex);
      where = placement;
      if (showsGrid) {
        lines = phLaserGrid(where.wall, wallPoint.x() - 1, wallPoint.y() - 1);
        where = {.wall = where.wall, .corners = where.corners};
      } else if (showsFrame) {
        lines = phLaserFrame();
      } else {
        for (const auto &[from, picture] : drawn)
          if (picture.lines)
            lines.insert(lines.end(), picture.lines->begin(),
                         picture.lines->end());
      }
      how = pace;
      // One that takes longer than a second is no picture.
      most = static_cast<size_t>(pointRate);
    }
    auto made = std::make_shared<const PhLaserPlan>(
        phLaserPlan(lines, where, how, most));
    std::lock_guard lock(mutex);
    plan = std::move(made);
  }

  // Forgets whoever has not been heard for too long.
  void dropGone() {
    {
      std::lock_guard lock(mutex);
      const auto now = Clock::now();
      if (std::erase_if(drawn, [&](const auto &each) {
            return now - each.second.at > kGone;
          }) == 0)
        return;
    }
    makePlan();
  }

  std::shared_ptr<const PhLaserPlan> current() const {
    std::lock_guard lock(mutex);
    return plan;
  }
  PhLaserOrder order() const {
    std::lock_guard lock(mutex);
    return {armed, pointRate, armings, stops};
  }
  PhLaserLimits limits() const {
    std::lock_guard lock(mutex);
    return {brightness, zones,
            static_cast<size_t>(standing * static_cast<float>(pointRate)),
            colorDelay};
  }
};

namespace {

class OutputDriver final : public PhDeviceResource::Driver {
public:
  OutputDriver(PhLaserOutputResource::Impl &impl, PhStatus &status,
               std::unique_ptr<PhLaserLink> link)
      : _impl(impl), _status(status), _link(std::move(link)),
        _stream([&impl] { return impl.current(); }) {}

  bool pump(std::chrono::milliseconds budget) override {
    const auto end = Clock::now() + budget;
    // In short turns, so that brightness and zones follow at once.
    while (Clock::now() < end) {
      _impl.dropGone();
      _stream.setLimits(_impl.limits());
      {
        std::lock_guard lock(_impl.mutex);
        _stream.setJumpStep(_impl.pace.jumpStep);
      }
      if (!_link->work(
              std::min(end, Clock::now() + 20ms),
              [this] { return _impl.order(); }, _stream)) {
        _status.error(_link->trouble());
        return false;
      }
    }
    _status.report(how());
    return true;
  }
  std::string describe() const override { return _link->describe(); }
  bool streams() const override { return _link->isConnected(); }

private:
  PhDiagnostic how() {
    const size_t stopped = _stream.stopped();
    // It begins at none again with every start.
    if (stopped != std::exchange(_stopped, stopped) && stopped > 0)
      _stoodAt = Clock::now();
    if (!_link->isConnected())
      return PhDiagnostic::info(
          std::format("Waiting to hear from {}.", describe()));
    const PhLaserOrder order = _impl.order();
    if (!_link->trouble().empty())
      return PhDiagnostic::error(_link->trouble());
    {
      std::lock_guard lock(_impl.mutex);
      if (!_impl.placement.corners.arePossible())
        return PhDiagnostic::error("Nothing is drawn: no square on a wall has "
                                   "corners like these. One of them is on the "
                                   "wrong side of the others.",
                                   {"resetCorners"});
    }
    if (!order.armed)
      return PhDiagnostic::info(std::format(
          "{} is there, and dark: Armed lets light out.", capital(describe())));
    const auto plan = _impl.current();
    if (plan->empty())
      return PhDiagnostic::info("Armed, with nothing to draw.");
    if (plan->leftOut > 0)
      return PhDiagnostic::warning(
          std::format("{} lines are left out: there are more than the beam "
                      "gets through in a second.",
                      plan->leftOut));
    if (_stoodAt != Clock::time_point{} && Clock::now() - _stoodAt < 1s)
      return PhDiagnostic::warning(
          "A beam that stood still was turned off (Standing).");
    const float refresh = static_cast<float>(order.rate) /
                          static_cast<float>(std::max<size_t>(
                              _stream.round(), plan->points.size()));
    const std::string what = std::format(
        "{} line{} in {} points, {:.0f} times a second", plan->lines,
        plan->lines == 1 ? "" : "s", plan->points.size(), refresh);
    if (refresh < kFlickers)
      return PhDiagnostic::warning(
          std::format("It flickers: {}. Draw less, or raise Point Rate as far "
                      "as the projector may go.",
                      what));
    return PhDiagnostic::ok(std::format("Drawing {} on {}.", what, describe()));
  }
  static std::string capital(std::string text) {
    if (!text.empty() && text[0] >= 'a' && text[0] <= 'z')
      text[0] = static_cast<char>(text[0] - 'a' + 'A');
    return text;
  }

  PhLaserOutputResource::Impl &_impl;
  PhStatus &_status;
  std::unique_ptr<PhLaserLink> _link;
  PhLaserStream _stream;
  size_t _stopped = 0;
  Clock::time_point _stoodAt{};
};

// While no projector is chosen.
class SearchDriver final : public PhDeviceResource::Driver {
public:
  SearchDriver(PhLaserOutputResource::Impl &impl, PhStatus &status,
               std::unique_ptr<PhLaserSearch> search)
      : _impl(impl), _status(status), _search(std::move(search)) {}

  bool pump(std::chrono::milliseconds budget) override {
    _search->work(Clock::now() + budget);
    const auto &found = _search->found();
    {
      std::lock_guard lock(_impl.mutex);
      _impl.found = found;
    }
    std::string names;
    for (const auto &[address, name] : found)
      names +=
          std::format("{}{} at {}", names.empty() ? "" : ", ", name, address);
    if (found.empty())
      _status.info("Looking for projectors: none is heard yet. Its address can "
                   "be put in Host, too.");
    else if (found.size() == 1)
      _status.info(std::format("Found {}.", names), {"useFound"});
    else
      _status.info(
          std::format("Put the address of one of these in Host: {}.", names));
    return true;
  }
  std::string describe() const override { return "a search for projectors"; }
  bool streams() const override { return false; }

private:
  PhLaserOutputResource::Impl &_impl;
  PhStatus &_status;
  std::unique_ptr<PhLaserSearch> _search;
};

} // namespace

PhLaserOutputResource::PhLaserOutputResource()
    : _impl(std::make_shared<Impl>()) {}
PhLaserOutputResource::~PhLaserOutputResource() { stopDriver(); }

std::unique_ptr<PhDeviceResource::Driver>
PhLaserOutputResource::openDriver(std::string &why) {
  PhLaserProtocol protocol;
  std::string host;
  int port = 0, service = 0;
  {
    std::lock_guard lock(_impl->mutex);
    protocol = _impl->protocol;
    host = _impl->host;
    port = _impl->port;
    service = _impl->service;
    _impl->found.clear();
  }
  const auto drive =
      [&](std::unique_ptr<PhLaserLink> link) -> std::unique_ptr<Driver> {
    if (!link)
      return nullptr;
    return std::make_unique<OutputDriver>(*_impl, statusReporter(),
                                          std::move(link));
  };
  if (protocol == PhLaserProtocol::Simulated)
    return drive(phLaserSimulatedLink());

  const bool idn = protocol == PhLaserProtocol::Idn;
  if (host.empty()) {
    const auto on = static_cast<uint16_t>(port != 0 ? port
                                          : idn ? PhIdn::Port
                                                : PhEtherDream::BroadcastPort);
    auto search = idn ? PhIdn::search(on, why) : PhEtherDream::search(on, why);
    if (!search)
      return nullptr;
    return std::make_unique<SearchDriver>(*_impl, statusReporter(),
                                          std::move(search));
  }
  PhIpAddress to;
  if (const auto literal = PhIpAddress::fromString(host))
    to = *literal;
  else if (const auto there =
               PhIpAddress::resolve(host, PhIpAddress::Family::IPv4);
           !there.empty())
    to = there.front();
  else {
    why = std::format("Cannot find the host '{}'.", host);
    return nullptr;
  }
  const PhEndpoint endpoint(to,
                            static_cast<uint16_t>(port != 0 ? port
                                                  : idn ? PhIdn::Port
                                                        : PhEtherDream::Port));
  return drive(idn ? PhIdn::open(endpoint, static_cast<uint8_t>(service), why)
                   : PhEtherDream::open(endpoint, why));
}

void PhLaserOutputResource::onDisable() {
  setArmed(false);
  setShowsFrame(false);
  setShowsGrid(false);
  PhDeviceResource::onDisable();
}

// ── Light ──────────────────────────────────────────────────────────────────

bool PhLaserOutputResource::armed() const { return get(_impl->armed); }
void PhLaserOutputResource::setArmed(bool armed) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->armed == armed)
      return;
    _impl->armed = armed;
    if (armed)
      ++_impl->armings;
  }
  PH_LOG_INFO("{}: {}", name(), armed ? "armed" : "no longer armed");
  notifyPropertyChanged("armed");
}
void PhLaserOutputResource::emergencyStop() {
  bool was = false;
  {
    std::lock_guard lock(_impl->mutex);
    ++_impl->stops;
    was = std::exchange(_impl->armed, false);
  }
  PH_LOG_WARN("{}: emergency stop", name());
  if (was)
    notifyPropertyChanged("armed");
}

// ── The picture ────────────────────────────────────────────────────────────

void PhLaserOutputResource::show(const void *from,
                                 std::shared_ptr<const PhLaserLines> lines) {
  {
    std::lock_guard lock(_impl->mutex);
    Impl::Drawn &drawn = _impl->drawn[from];
    drawn.at = Clock::now();
    if (drawn.lines == lines)
      return;
    drawn.lines = std::move(lines);
  }
  _impl->makePlan();
}
void PhLaserOutputResource::takeBack(const void *from) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->drawn.erase(from) == 0)
      return;
  }
  _impl->makePlan();
}

std::shared_ptr<const PhLaserPlan> PhLaserOutputResource::plan() const {
  return _impl->current();
}

float PhLaserOutputResource::refresh() const {
  const size_t points = plan()->points.size();
  return points == 0
             ? 0.0f
             : static_cast<float>(pointRate()) / static_cast<float>(points);
}

std::vector<PhLaserPoint> PhLaserOutputResource::preview() const {
  const auto plan = _impl->current();
  if (plan->empty())
    return {};
  PhLaserLimits limits = _impl->limits();
  limits.brightness = 1.0f;
  const size_t standing = limits.mostStanding;
  PhLaserStream stream([&] { return plan; });
  stream.setLimits(std::move(limits));
  stream.setJumpStep(jumpStep());
  std::vector<PhLaserPoint> points;
  // Gone through until a beam that stands has been turned off.
  size_t before = 0;
  do {
    points.clear();
    stream.take(1, points);
    stream.take(stream.round() - 1, points);
    before += points.size();
  } while (before <= standing + points.size() * 2);
  return points;
}

// ── Settings ───────────────────────────────────────────────────────────────

template <typename T> T PhLaserOutputResource::get(const T &field) const {
  std::lock_guard lock(_impl->mutex);
  return field;
}
template <typename T>
void PhLaserOutputResource::change(T &field, const T &value, const char *name) {
  {
    std::lock_guard lock(_impl->mutex);
    if (field == value)
      return;
    field = value;
  }
  notifyPropertyChanged(name);
}

namespace {
float finite(float value, float without, float least, float most) {
  return std::isfinite(value) ? std::clamp(value, least, most) : without;
}
} // namespace

PhLaserProtocol PhLaserOutputResource::protocol() const {
  return get(_impl->protocol);
}
void PhLaserOutputResource::setProtocol(PhLaserProtocol protocol) {
  if (this->protocol() == protocol)
    return;
  setArmed(false); // it was for another projector
  change(_impl->protocol, protocol, "protocol");
  restartDriver();
  notifyPropertyChanged("isNetworked");
}
bool PhLaserOutputResource::isNetworked() const {
  return protocol() != PhLaserProtocol::Simulated;
}
std::string PhLaserOutputResource::host() const { return get(_impl->host); }
void PhLaserOutputResource::setHost(const std::string &host) {
  if (this->host() == host)
    return;
  setArmed(false);
  change(_impl->host, host, "host");
  restartDriver();
}
void PhLaserOutputResource::useFound() {
  std::string address;
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->found.size() == 1)
      address = _impl->found.begin()->first;
  }
  if (!address.empty())
    setHost(address);
}
int PhLaserOutputResource::service() const { return get(_impl->service); }
void PhLaserOutputResource::setService(int service) {
  service = std::clamp(service, 0, 255);
  if (this->service() == service)
    return;
  setArmed(false);
  change(_impl->service, service, "service");
  restartDriver();
}
void PhLaserOutputResource::setPort(int port) {
  {
    std::lock_guard lock(_impl->mutex);
    _impl->port = port;
  }
  restartDriver();
}

float PhLaserOutputResource::brightness() const {
  return get(_impl->brightness);
}
void PhLaserOutputResource::setBrightness(float brightness) {
  change(_impl->brightness, finite(brightness, 0.0f, 0.0f, 1.0f), "brightness");
}
std::vector<PhLaserZone> PhLaserOutputResource::zones() const {
  return get(_impl->zones);
}
void PhLaserOutputResource::setZones(const std::vector<PhLaserZone> &zones) {
  change(_impl->zones, zones, "zones");
}
float PhLaserOutputResource::standing() const { return get(_impl->standing); }
void PhLaserOutputResource::setStanding(float seconds) {
  change(_impl->standing, finite(seconds, 0.1f, 0.0f, 10.0f), "standing");
}

PhVector2f PhLaserOutputResource::size() const {
  return get(_impl->placement.size);
}
void PhLaserOutputResource::setSize(const PhVector2f &size) {
  change(_impl->placement.size,
         PhVector2f{finite(size.x(), 0.5f, 0.0f, 10.0f),
                    finite(size.y(), 0.5f, 0.0f, 10.0f)},
         "size");
  _impl->makePlan();
}
PhVector2f PhLaserOutputResource::position() const {
  return get(_impl->placement.position);
}
void PhLaserOutputResource::setPosition(const PhVector2f &position) {
  change(_impl->placement.position,
         PhVector2f{finite(position.x(), 0.0f, -10.0f, 10.0f),
                    finite(position.y(), 0.0f, -10.0f, 10.0f)},
         "position");
  _impl->makePlan();
}
float PhLaserOutputResource::turn() const { return get(_impl->placement.turn); }
void PhLaserOutputResource::setTurn(float degrees) {
  change(_impl->placement.turn, std::isfinite(degrees) ? degrees : 0.0f,
         "turn");
  _impl->makePlan();
}
bool PhLaserOutputResource::mirrorX() const {
  return get(_impl->placement.mirrorX);
}
void PhLaserOutputResource::setMirrorX(bool mirror) {
  change(_impl->placement.mirrorX, mirror, "mirrorX");
  _impl->makePlan();
}
bool PhLaserOutputResource::mirrorY() const {
  return get(_impl->placement.mirrorY);
}
void PhLaserOutputResource::setMirrorY(bool mirror) {
  change(_impl->placement.mirrorY, mirror, "mirrorY");
  _impl->makePlan();
}

void PhLaserOutputResource::setCorner(PhVector2f PhLaserCorners::*corner,
                                      const PhVector2f &to, const char *name) {
  if (!std::isfinite(to.x()) || !std::isfinite(to.y()))
    return;
  change(_impl->placement.corners.*corner,
         PhVector2f{std::clamp(to.x(), -3.0f, 3.0f),
                    std::clamp(to.y(), -3.0f, 3.0f)},
         name);
  _impl->makePlan();
}
PhVector2f PhLaserOutputResource::topLeft() const {
  return get(_impl->placement.corners.topLeft);
}
void PhLaserOutputResource::setTopLeft(const PhVector2f &corner) {
  setCorner(&PhLaserCorners::topLeft, corner, "topLeft");
}
PhVector2f PhLaserOutputResource::topRight() const {
  return get(_impl->placement.corners.topRight);
}
void PhLaserOutputResource::setTopRight(const PhVector2f &corner) {
  setCorner(&PhLaserCorners::topRight, corner, "topRight");
}
PhVector2f PhLaserOutputResource::bottomRight() const {
  return get(_impl->placement.corners.bottomRight);
}
void PhLaserOutputResource::setBottomRight(const PhVector2f &corner) {
  setCorner(&PhLaserCorners::bottomRight, corner, "bottomRight");
}
PhVector2f PhLaserOutputResource::bottomLeft() const {
  return get(_impl->placement.corners.bottomLeft);
}
void PhLaserOutputResource::setBottomLeft(const PhVector2f &corner) {
  setCorner(&PhLaserCorners::bottomLeft, corner, "bottomLeft");
}
void PhLaserOutputResource::resetCorners() {
  // All at once: on the way there they may be none that are possible.
  {
    std::lock_guard lock(_impl->mutex);
    _impl->placement.corners = {};
  }
  _impl->makePlan();
  for (const char *name : {"topLeft", "topRight", "bottomRight", "bottomLeft"})
    notifyPropertyChanged(name);
}

PhLaserWall PhLaserOutputResource::wall() const {
  return get(_impl->placement.wall);
}
void PhLaserOutputResource::changeWall(const PhLaserWall &wall) {
  {
    std::lock_guard lock(_impl->mutex);
    if (_impl->placement.wall == wall)
      return;
    _impl->placement.wall = wall;
    // Of a smaller grid it may be none.
    PhVector2i &point = _impl->wallPoint;
    point = {std::min(point.x(), wall.columns), std::min(point.y(), wall.rows)};
  }
  _impl->makePlan();
  for (const char *name :
       {"wall", "wallGrid", "isWallRound", "wallPoint", "wallMove"})
    notifyPropertyChanged(name);
}
void PhLaserOutputResource::setWall(const PhLaserWall &wall) {
  changeWall(wall.mended());
}
PhVector2i PhLaserOutputResource::wallGrid() const {
  const PhLaserWall now = wall();
  return {now.columns, now.rows};
}
void PhLaserOutputResource::setWallGrid(const PhVector2i &grid) {
  changeWall(wall().withGrid(grid.x(), grid.y()));
}
bool PhLaserOutputResource::isWallRound() const { return wall().isRound; }
void PhLaserOutputResource::setWallRound(bool isRound) {
  PhLaserWall other = wall();
  other.isRound = isRound;
  changeWall(other);
}
PhVector2i PhLaserOutputResource::wallPoint() const {
  return get(_impl->wallPoint);
}
void PhLaserOutputResource::setWallPoint(const PhVector2i &point) {
  const PhVector2i grid = wallGrid();
  const PhVector2i wanted{std::clamp(point.x(), 1, grid.x()),
                          std::clamp(point.y(), 1, grid.y())};
  if (wallPoint() == wanted)
    return;
  change(_impl->wallPoint, wanted, "wallPoint");
  notifyPropertyChanged("wallMove");
  if (showsGrid())
    _impl->makePlan();
}
PhVector2f PhLaserOutputResource::wallMove() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->placement.wall.moveOf(_impl->wallPoint.x() - 1,
                                      _impl->wallPoint.y() - 1);
}
void PhLaserOutputResource::setWallMove(const PhVector2f &move) {
  if (!std::isfinite(move.x()) || !std::isfinite(move.y()))
    return;
  PhLaserWall moved;
  {
    std::lock_guard lock(_impl->mutex);
    moved = _impl->placement.wall;
    const PhVector2i &point = _impl->wallPoint;
    moved.moves[static_cast<size_t>((point.y() - 1) * moved.columns +
                                    point.x() - 1)] = move;
  }
  setWall(moved);
}
void PhLaserOutputResource::resetWall() {
  PhLaserWall flat = wall();
  std::ranges::fill(flat.moves, PhVector2f{0.0f, 0.0f});
  changeWall(flat);
}
bool PhLaserOutputResource::showsGrid() const { return get(_impl->showsGrid); }
void PhLaserOutputResource::setShowsGrid(bool shows) {
  if (shows)
    change(_impl->showsFrame, false, "showsFrame");
  change(_impl->showsGrid, shows, "showsGrid");
  _impl->makePlan();
}

bool PhLaserOutputResource::showsFrame() const {
  return get(_impl->showsFrame);
}
void PhLaserOutputResource::setShowsFrame(bool shows) {
  if (shows)
    change(_impl->showsGrid, false, "showsGrid");
  change(_impl->showsFrame, shows, "showsFrame");
  _impl->makePlan();
}

int PhLaserOutputResource::pointRate() const { return get(_impl->pointRate); }
void PhLaserOutputResource::setPointRate(int rate) {
  change(_impl->pointRate, std::clamp(rate, 1000, 100000), "pointRate");
  _impl->makePlan();
}
float PhLaserOutputResource::lineStep() const {
  return get(_impl->pace.lineStep);
}
void PhLaserOutputResource::setLineStep(float step) {
  change(_impl->pace.lineStep, finite(step, 0.01f, 0.001f, 0.1f), "lineStep");
  _impl->makePlan();
}
float PhLaserOutputResource::jumpStep() const {
  return get(_impl->pace.jumpStep);
}
void PhLaserOutputResource::setJumpStep(float step) {
  change(_impl->pace.jumpStep, finite(step, 0.04f, 0.001f, 0.2f), "jumpStep");
  _impl->makePlan();
}
int PhLaserOutputResource::cornerPoints() const {
  return get(_impl->pace.cornerPoints);
}
void PhLaserOutputResource::setCornerPoints(int points) {
  change(_impl->pace.cornerPoints, std::clamp(points, 0, 100), "cornerPoints");
  _impl->makePlan();
}
int PhLaserOutputResource::endPoints() const {
  return get(_impl->pace.endPoints);
}
void PhLaserOutputResource::setEndPoints(int points) {
  change(_impl->pace.endPoints, std::clamp(points, 0, 100), "endPoints");
  _impl->makePlan();
}
int PhLaserOutputResource::colorDelay() const { return get(_impl->colorDelay); }
void PhLaserOutputResource::setColorDelay(int points) {
  change(_impl->colorDelay, std::clamp(points, 0, 50), "colorDelay");
}

PH_REGISTRATION {
  PhEnum<PhLaserProtocol>("LaserProtocol")
      .module("Laser")
      .value("Simulated", PhLaserProtocol::Simulated)
      .value("EtherDream", PhLaserProtocol::EtherDream)
      .value("Idn", PhLaserProtocol::Idn);

  using Z = PhLaserZone;
  PhType<Z>("LaserZone")
      .module("Laser")
      .constructor<>()
      .typeMeta(PhMeta::Description,
                "A part of what a laser projector reaches that no light may go "
                "to.")
      .property("position", &Z::position)
      .meta(PhMeta::Description,
            "Its middle: -1 is the left or the bottom of what the projector "
            "reaches, 1 the right or the top.")
      .property("size", &Z::size)
      .meta(PhMeta::Description, "2 is all there is from one side to the "
                                 "other.");

  using W = PhLaserWall;
  PhType<W>("LaserWall")
      .module("Laser")
      .constructor<>()
      .typeMeta(PhMeta::Description,
                "How a wall that is not flat moves what is drawn on it.")
      .property("columns", &W::columns)
      .property("rows", &W::rows)
      .property("moves", &W::moves)
      .property("isRound", &W::isRound);

  using T = PhLaserOutputResource;
  PhType<T>("LaserOutputResource")
      .module("Laser")
      .constructor<>()
      .base<PhDeviceResource>()
      .typeMeta(PhMeta::Category, "Device")
      .typeMeta(PhMeta::AssetIcon, "bolt")
      .typeMeta(PhMeta::Label, "Laser Output")
      .typeMeta(PhMeta::Description,
                "A show laser projector, which draws what Laser Send nodes "
                "give it.")
      .property("protocol", &T::protocol, &T::setProtocol)
      .meta(PhMeta::Description,
            "Simulated is no projector, to make a picture without one. Ether "
            "Dream is the interface of that name; Idn is any that speaks the "
            "ILDA Digital Network.")
      .readOnlyProperty("isNetworked", &T::isNetworked)
      .meta(PhMeta::EditorVisible, false)
      .meta(PhMeta::Transient)
      .property("host", &T::host, &T::setHost)
      .meta(PhMeta::EditorVisibleWhen, "isNetworked")
      .meta(PhMeta::Description,
            "The projector's address or name. While it is empty the status "
            "says which are found.")
      .property("service", &T::service, &T::setService)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 255)
      .meta(PhMeta::EditorVisibleWhen, "protocol")
      .meta(PhMeta::EditorVisibleEquals, PhLaserProtocol::Idn)
      .meta(PhMeta::Description,
            "Which projector of the unit, when it has several. 0 is its own "
            "choice.")
      .property("armed", &T::armed, &T::setArmed)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Lets light out. It is off when a project is opened, when nothing "
            "uses this any more, and with another protocol or host.")
      .property("brightness", &T::brightness, &T::setBrightness)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 1.0f)
      .meta(PhMeta::Description,
            "The most light there is, whatever the picture has. Some lasers "
            "give none at a low one.")
      .property("zones", &T::zones, &T::setZones)
      .meta(PhMeta::Widget, "records")
      .meta(PhMeta::Description,
            "Where no light may go, in what the projector reaches, however the "
            "picture is placed. Leave a margin: the beam is a little behind "
            "what it is told.")
      .property("standing", &T::standing, &T::setStanding)
      .meta(PhMeta::Min, 0.0f)
      .meta(PhMeta::Max, 10.0f)
      .meta(PhMeta::Description,
            "How many seconds a beam may stand still before it is turned off. "
            "0 lets it stand, for beams that are meant to.")
      .property("size", &T::size, &T::setSize)
      .meta(PhMeta::Description,
            "How much of what the projector reaches the picture takes. 1 is "
            "all of it, or all that lies between the corners below.")
      .property("position", &T::position, &T::setPosition)
      .meta(PhMeta::Description,
            "Where its middle is: 1 is the right or the top of what the "
            "projector reaches.")
      .property("turn", &T::turn, &T::setTurn)
      .meta(PhMeta::Description, "In degrees clockwise.")
      .property("mirrorX", &T::mirrorX, &T::setMirrorX)
      .meta(PhMeta::Description, "Left for right, as from behind a screen.")
      .property("mirrorY", &T::mirrorY, &T::setMirrorY)
      .meta(PhMeta::Description, "Upside down, for one that hangs.")
      .property("topLeft", &T::topLeft, &T::setTopLeft)
      .meta(PhMeta::Description,
            "For a projector that looks at its wall from the side: where it "
            "points, from -1 to 1, for this corner of an upright square "
            "there. The picture lies in that square. Set the four by Shows "
            "Frame.")
      .property("topRight", &T::topRight, &T::setTopRight)
      .property("bottomRight", &T::bottomRight, &T::setBottomRight)
      .property("bottomLeft", &T::bottomLeft, &T::setBottomLeft)
      .property("showsFrame", &T::showsFrame, &T::setShowsFrame)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Draws a square with a circle and an arrow up in place of the "
            "picture, as large as it is, to set the corners by.")
      .property("wall", &T::wall, &T::setWall)
      .meta(PhMeta::EditorVisible, false)
      .property("wallGrid", &T::wallGrid, &T::setWallGrid)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "For a wall that is not flat: how many columns and rows of points "
            "it is fitted by, 2 to 17 each. Another number keeps the shape.")
      .property("isWallRound", &T::isWallRound, &T::setWallRound)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Label, "Round Wall")
      .meta(PhMeta::Description,
            "Smooth from point to point, for a column or a dome. Off, lines "
            "bend at the grid, for the corner of a room.")
      .property("wallPoint", &T::wallPoint, &T::setWallPoint)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Which point Wall Move is of: its column from the left and its row "
            "from the top, from 1. Shows Grid has a ring around it.")
      .property("wallMove", &T::wallMove, &T::setWallMove)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Step, 0.005)
      .meta(PhMeta::Description,
            "How far that point is moved to the right and up. 1 is half of the "
            "way across.")
      .property("showsGrid", &T::showsGrid, &T::setShowsGrid)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "Draws the grid in place of the picture, to move its points by. It "
            "goes all across what lies between the corners, however small the "
            "picture is.")
      .property("pointRate", &T::pointRate, &T::setPointRate)
      .meta(PhMeta::Min, 1000)
      .meta(PhMeta::Max, 100000)
      .meta(PhMeta::Description,
            "Points a second. More than the projector's mirrors are made for "
            "can break them: its papers say how many.")
      .property("lineStep", &T::lineStep, &T::setLineStep)
      .meta(PhMeta::Min, 0.001f)
      .meta(PhMeta::Max, 0.1f)
      .meta(PhMeta::Description,
            "How far it goes from point to point on a line, of the whole "
            "width. Less is brighter and slower.")
      .property("jumpStep", &T::jumpStep, &T::setJumpStep)
      .meta(PhMeta::Min, 0.001f)
      .meta(PhMeta::Max, 0.2f)
      .meta(PhMeta::Description,
            "How far from point to point on the dark way to the next line.")
      .property("cornerPoints", &T::cornerPoints, &T::setCornerPoints)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 100)
      .meta(PhMeta::Description,
            "How many points it waits where a line turns back; half as many at "
            "a right angle. More makes corners sharper.")
      .property("endPoints", &T::endPoints, &T::setEndPoints)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 100)
      .meta(PhMeta::Description,
            "How many points it waits in the dark before a line begins. More "
            "takes away tails.")
      .property("colorDelay", &T::colorDelay, &T::setColorDelay)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 50)
      .meta(PhMeta::Description,
            "How many points later the light comes, for mirrors that are "
            "behind it: lines then begin and end where they should.")
      .readOnlyProperty("refresh", &T::refresh)
      .meta(PhMeta::Transient)
      .meta(PhMeta::Description,
            "How often a second the whole picture is drawn.")
      .method("resetCorners", &T::resetCorners)
      .meta(PhMeta::Description,
            "The corners of a projector that looks at its wall straight on.")
      .method("resetWall", &T::resetWall)
      .meta(PhMeta::Description, "A flat wall again.")
      .method("useFound", &T::useFound)
      .meta(PhMeta::Description, "Put the projector that was found in Host.")
      .method("emergencyStop", &T::emergencyStop)
      .meta(PhMeta::Description,
            "Dark at once, and no longer armed. It does not replace the "
            "projector's own emergency stop.");
}
