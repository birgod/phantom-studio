#include "network/PhTuio.hpp"

#include "network/PhOsc.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <climits>
#include <cmath>
#include <initializer_list>
#include <map>
#include <numbers>
#include <set>
#include <utility>

namespace {

constexpr float kTurn = 2.0f * std::numbers::pi_v<float>;
constexpr std::array<const char *, 3> kAddresses = {
    "/tuio/2Dcur", "/tuio/2Dobj", "/tuio/2Dblb"};

// Anybody may send to the port, so there is an end to what is kept.
constexpr size_t kMostSources = 32;
constexpr size_t kMostThings = 4096;
constexpr float kFarthest = 100.0f; // surfaces, or surfaces a second

// A frame's number this far behind, or after this long, is a tracker that was
// started again and not a packet that came late.
constexpr int64_t kRestartedBy = 100;
constexpr int64_t kLateNs = 1'000'000'000;
// Of what does not move nothing is said, so its last speed is an old one.
constexpr int64_t kStandsNs = 200'000'000;
// Slower than this it stands still, m/s.
constexpr float kStill = 0.05f;

float sign(float value) { return value < 0.0f ? -1.0f : 1.0f; }

// 0 to 2 pi.
float wrapped(float angle) {
  const float turned = std::fmod(angle, kTurn);
  return turned < 0.0f ? turned + kTurn : turned;
}

std::optional<int> integer(const PhVariant &value) {
  if (!value.isNumeric())
    return std::nullopt;
  const double number = value.toReal();
  if (!(std::abs(number) < 2147483648.0))
    return std::nullopt;
  return static_cast<int>(number);
}

// What a set says after its command, or nothing if it is not one.
std::optional<PhTuioThing> readSet(PhTuioProfile profile,
                                   std::span<const PhVariant> arguments) {
  PhTuioThing thing;
  std::vector<float *> values;
  size_t at = 0;
  const auto whole = [&](int &into) {
    const auto value =
        at < arguments.size() ? integer(arguments[at]) : std::nullopt;
    ++at;
    into = value.value_or(0);
    return value.has_value();
  };
  if (!whole(thing.session))
    return std::nullopt;
  float *const x = &thing.position.x(), *const y = &thing.position.y();
  float *const vx = &thing.velocity.x(), *const vy = &thing.velocity.y();
  switch (profile) {
  case PhTuioProfile::Cursors: // s x y X Y m
    values = {x, y, vx, vy, &thing.acceleration};
    break;
  case PhTuioProfile::Objects: // s i x y a X Y A m r
    if (!whole(thing.marker))
      return std::nullopt;
    values = {x,
              y,
              &thing.angle,
              vx,
              vy,
              &thing.turning,
              &thing.acceleration,
              &thing.turningAcceleration};
    break;
  case PhTuioProfile::Blobs: // s x y a w h f X Y A m r
    values = {x,
              y,
              &thing.angle,
              &thing.size.x(),
              &thing.size.y(),
              &thing.area,
              vx,
              vy,
              &thing.turning,
              &thing.acceleration,
              &thing.turningAcceleration};
    break;
  }
  for (float *value : values) {
    // What follows the place is left out by some.
    if (at >= arguments.size()) {
      if (value == x || value == y)
        return std::nullopt;
      break;
    }
    if (!arguments[at].isNumeric())
      return std::nullopt;
    *value = static_cast<float>(arguments[at++].toReal());
    if (!std::isfinite(*value))
      return std::nullopt;
  }
  if (std::abs(*x) > kFarthest || std::abs(*y) > kFarthest ||
      std::abs(*vx) > kFarthest || std::abs(*vy) > kFarthest)
    return std::nullopt;
  thing.size = {std::clamp(thing.size.x(), 0.0f, 1.0f),
                std::clamp(thing.size.y(), 0.0f, 1.0f)};
  return thing;
}

} // namespace

// --- Area --------------------------------------------------------------------

std::optional<PhVector2f>
PhTuioArea::surface(const PhVector3f &position) const {
  const float spanX = max.x() - min.x(), spanZ = max.y() - min.y();
  if (spanX == 0.0f || spanZ == 0.0f)
    return std::nullopt;
  return PhVector2f((position.x() - min.x()) / spanX,
                    (position.z() - min.y()) / spanZ);
}

PhTrackedObject PhTuioArea::object(const PhTuioThing &thing) const {
  const float spanX = max.x() - min.x(), spanZ = max.y() - min.y();
  PhTrackedObject out;
  out.position = PhVector3f(min.x() + thing.position.x() * spanX, 0.0f,
                            min.y() + thing.position.y() * spanZ);
  out.velocity =
      PhVector3f(thing.velocity.x() * spanX, 0.0f, thing.velocity.y() * spanZ);
  out.width = thing.size.x() * std::abs(spanX);
  out.depth = thing.size.y() * std::abs(spanZ);
  // Its x is (cos, sin) on the surface, and a node's is (cos, -sin) on x, z.
  if (thing.angle != 0.0f || spanX < 0.0f)
    out.yaw = std::atan2(-sign(spanZ) * std::sin(thing.angle),
                         sign(spanX) * std::cos(thing.angle));
  out.motion = out.velocity.norm() < kStill ? PhObjectMotion::Stopped
                                            : PhObjectMotion::Moving;
  return out;
}

std::optional<PhTuioThing>
PhTuioArea::thing(const PhTrackedObject &object) const {
  const auto at = surface(object.position);
  if (!at || !(at->x() >= 0.0f && at->x() <= 1.0f) ||
      !(at->y() >= 0.0f && at->y() <= 1.0f))
    return std::nullopt;
  const float spanX = max.x() - min.x(), spanZ = max.y() - min.y();
  PhTuioThing out;
  out.session = object.id;
  const char *const end = object.label.data() + object.label.size();
  int marker = 0;
  if (const auto read = std::from_chars(object.label.data(), end, marker);
      read.ec == std::errc() && read.ptr == end)
    out.marker = marker;
  out.position = *at;
  out.angle = wrapped(std::atan2(-sign(spanZ) * std::sin(object.yaw),
                                 sign(spanX) * std::cos(object.yaw)));
  out.size = {std::clamp(object.width / std::abs(spanX), 0.0f, 1.0f),
              std::clamp(object.depth / std::abs(spanZ), 0.0f, 1.0f)};
  out.area = out.size.x() * out.size.y();
  out.velocity = {object.velocity.x() / spanX, object.velocity.z() / spanZ};
  return out;
}

// --- Reader ------------------------------------------------------------------

struct PhTuioReader::Impl {
  struct Held {
    PhTuioThing thing;
    int64_t setNs = 0;
  };
  struct Profile {
    int64_t sequence = -1;
    int64_t takenNs = 0;
    std::map<int, Held> things; // by session
  };
  struct Known {
    int id = 0;
    int64_t firstNs = 0;
  };
  struct Source {
    int64_t heardNs = 0;
    std::array<Profile, 3> profiles;
    std::map<int, Known> touches; // by session, a finger's and a blob's alike
    std::map<int, Known> markers;
  };
  // What was said since the last fseq.
  struct Open {
    int64_t heardNs = 0;
    std::string source;
    std::optional<std::set<int>> alive;
    std::vector<PhTuioThing> sets;
  };

  std::string wanted;
  std::map<std::string, Source> sources;
  std::map<std::string, int64_t> others; // when each was heard
  std::map<std::pair<std::string, size_t>, Open> open;
  int lastId = 0;

  bool isWanted(const std::string &source) const {
    if (wanted.empty() || source == wanted)
      return true;
    const size_t split = source.rfind('@');
    return split != std::string::npos &&
           (source.compare(0, split, wanted) == 0 ||
            source.compare(split + 1, std::string::npos, wanted) == 0);
  }

  News everythingOf(const Source &source) const {
    return {!source.touches.empty(), !source.markers.empty()};
  }

  // A frame is complete. Whether it was taken.
  bool close(const Open &said, size_t profileIndex, int64_t sequence,
             const std::string &from, int64_t now) {
    std::string name = said.source.empty() ? from : said.source;
    if (!said.source.empty() && name.find('@') == std::string::npos)
      name += "@" + from;
    if (!isWanted(name)) {
      if (others.contains(name) || others.size() < kMostSources)
        others[name] = now;
      return false;
    }
    if (!sources.contains(name) && sources.size() >= kMostSources)
      return false;
    Source &source = sources[name];
    source.heardNs = now;
    Profile &profile = source.profiles[profileIndex];
    // -1 says it again: it has no place in the order.
    if (sequence >= 0) {
      const int64_t behind = profile.sequence - sequence;
      if (behind > 0 && behind < kRestartedBy &&
          now - profile.takenNs < kLateNs)
        return false;
      profile.sequence = sequence;
      profile.takenNs = now;
    }
    if (said.alive)
      std::erase_if(profile.things, [&](const auto &entry) {
        return !said.alive->contains(entry.first);
      });
    for (const PhTuioThing &thing : said.sets) {
      if (said.alive && !said.alive->contains(thing.session))
        continue;
      const auto known = profile.things.find(thing.session);
      if (known == profile.things.end() && profile.things.size() >= kMostThings)
        continue;
      Held held{thing, now};
      // Some send no speed.
      if (known != profile.things.end() && thing.velocity.x() == 0.0f &&
          thing.velocity.y() == 0.0f && now > known->second.setNs) {
        const float dt = static_cast<float>(now - known->second.setNs) * 1e-9f;
        held.thing.velocity =
            (thing.position - known->second.thing.position) / dt;
      }
      profile.things[thing.session] = held;
    }
    number(source, now);
    return true;
  }

  // Numbers what is new, and forgets the numbers of what is gone.
  void number(Source &source, int64_t now) {
    const auto numberThose = [&](std::map<int, Known> &known,
                                 std::initializer_list<PhTuioProfile> of) {
      const auto isThere = [&](int session) {
        return std::ranges::any_of(of, [&](PhTuioProfile profile) {
          return source.profiles[static_cast<size_t>(profile)].things.contains(
              session);
        });
      };
      std::erase_if(known,
                    [&](const auto &entry) { return !isThere(entry.first); });
      for (const PhTuioProfile profile : of)
        for (const auto &[session, _] :
             source.profiles[static_cast<size_t>(profile)].things)
          if (!known.contains(session))
            known[session] = {++lastId, now};
    };
    numberThose(source.touches, {PhTuioProfile::Cursors, PhTuioProfile::Blobs});
    numberThose(source.markers, {PhTuioProfile::Objects});
  }

  static Thing thingOf(const Held &held, const Known &known, int64_t now) {
    Thing out;
    static_cast<PhTuioThing &>(out) = held.thing;
    out.id = known.id;
    out.firstNs = known.firstNs;
    if (now - held.setNs > kStandsNs) {
      out.velocity = {0.0f, 0.0f};
      out.acceleration = out.turning = out.turningAcceleration = 0.0f;
    }
    return out;
  }
};

PhTuioReader::PhTuioReader() : _impl(std::make_unique<Impl>()) {}
PhTuioReader::~PhTuioReader() = default;

void PhTuioReader::reset() {
  _impl->sources.clear();
  _impl->others.clear();
  _impl->open.clear();
}

void PhTuioReader::setSource(const std::string &source) {
  _impl->wanted = source;
  _impl->others.clear();
  std::erase_if(_impl->sources, [&](const auto &entry) {
    return !_impl->isWanted(entry.first);
  });
}

PhTuioReader::News PhTuioReader::take(std::string_view packet,
                                      const std::string &from, int64_t nowNs) {
  News news;
  std::vector<PhOscMessage> messages;
  if (!phOscDecode(packet, messages))
    return news;
  for (const PhOscMessage &message : messages) {
    const auto address = std::ranges::find(kAddresses, message.address);
    if (address == kAddresses.end() || message.arguments.empty() ||
        !message.arguments[0].isString())
      continue;
    const auto index = static_cast<size_t>(address - kAddresses.begin());
    const std::pair key(from, index);
    if (!_impl->open.contains(key) && _impl->open.size() >= 3 * kMostSources)
      continue;
    Impl::Open &open = _impl->open[key];
    open.heardNs = nowNs;
    const std::string command = message.arguments[0].toString();
    const auto rest = std::span(message.arguments).subspan(1);
    if (command == "source") {
      if (!rest.empty() && rest[0].isString())
        open.source = rest[0].toString();
    } else if (command == "alive") {
      open.alive.emplace();
      for (const PhVariant &argument : rest)
        if (const auto session = integer(argument))
          open.alive->insert(*session);
    } else if (command == "set") {
      if (const auto thing = readSet(static_cast<PhTuioProfile>(index), rest);
          thing && open.sets.size() < kMostThings)
        open.sets.push_back(*thing);
    } else if (command == "fseq") {
      const auto sequence = rest.empty() ? std::nullopt : integer(rest[0]);
      if (_impl->close(open, index, sequence.value_or(-1), from, nowNs))
        (static_cast<PhTuioProfile>(index) == PhTuioProfile::Objects
             ? news.markers
             : news.touches) = true;
      _impl->open.erase(key);
    }
  }
  return news;
}

PhTuioReader::News PhTuioReader::expire(int64_t nowNs, int64_t quietNs) {
  News news;
  std::erase_if(_impl->sources, [&](const auto &entry) {
    if (nowNs - entry.second.heardNs <= quietNs)
      return false;
    const News its = _impl->everythingOf(entry.second);
    news.touches |= its.touches;
    news.markers |= its.markers;
    return true;
  });
  std::erase_if(_impl->others, [&](const auto &entry) {
    return nowNs - entry.second > quietNs;
  });
  // Halves of frames whose other half never came.
  std::erase_if(_impl->open, [&](const auto &entry) {
    return nowNs - entry.second.heardNs > quietNs;
  });
  return news;
}

std::vector<PhTuioReader::Thing> PhTuioReader::touches(int64_t nowNs) const {
  std::vector<Thing> out;
  for (const auto &[_, source] : _impl->sources) {
    const auto &cursors =
        source.profiles[static_cast<size_t>(PhTuioProfile::Cursors)].things;
    const auto &blobs =
        source.profiles[static_cast<size_t>(PhTuioProfile::Blobs)].things;
    for (const auto &[session, known] : source.touches) {
      const auto cursor = cursors.find(session);
      const auto blob = blobs.find(session);
      if (cursor == cursors.end()) {
        out.push_back(Impl::thingOf(blob->second, known, nowNs));
        continue;
      }
      out.push_back(Impl::thingOf(cursor->second, known, nowNs));
      if (blob != blobs.end()) {
        out.back().size = blob->second.thing.size;
        out.back().area = blob->second.thing.area;
        out.back().angle = blob->second.thing.angle;
      }
    }
  }
  std::ranges::sort(out, {}, &Thing::id);
  return out;
}

std::vector<PhTuioReader::Thing> PhTuioReader::markers(int64_t nowNs) const {
  std::vector<Thing> out;
  for (const auto &[_, source] : _impl->sources) {
    const auto &things =
        source.profiles[static_cast<size_t>(PhTuioProfile::Objects)].things;
    for (const auto &[session, known] : source.markers)
      out.push_back(Impl::thingOf(things.at(session), known, nowNs));
  }
  std::ranges::sort(out, {}, &Thing::id);
  return out;
}

std::vector<std::string> PhTuioReader::sources() const {
  std::vector<std::string> out;
  for (const auto &[name, _] : _impl->sources)
    out.push_back(name);
  return out;
}

std::vector<std::string> PhTuioReader::others() const {
  std::vector<std::string> out;
  for (const auto &[name, _] : _impl->others)
    out.push_back(name);
  return out;
}

// --- Writer ------------------------------------------------------------------

struct PhTuioWriter::Impl {
  struct Before {
    float speed = 0.0f;
    float angle = 0.0f;
    float turning = 0.0f;
  };
  PhTuioProfile profile = PhTuioProfile::Cursors;
  std::string source;
  int sequence = 0;
  int64_t lastNs = 0;
  std::map<int, Before> before; // by session
};

PhTuioWriter::PhTuioWriter(PhTuioProfile profile, std::string source,
                           int sequence)
    : _impl(std::make_unique<Impl>()) {
  _impl->profile = profile;
  _impl->source = std::move(source);
  _impl->sequence = sequence;
}

PhTuioWriter::~PhTuioWriter() = default;

int PhTuioWriter::sequence() const { return _impl->sequence; }

std::vector<std::string>
PhTuioWriter::frame(std::span<const PhTuioThing> things, int64_t nowNs,
                    size_t largest) {
  const std::string address = kAddresses[static_cast<size_t>(_impl->profile)];
  const auto message = [&](const char *command) {
    PhOscMessage out;
    out.address = address;
    out.arguments.emplace_back(command);
    return out;
  };
  // In a bundle each has its length before it.
  const auto sizeOf = [](const PhOscMessage &one) {
    return phOscEncode(one).size() + 4;
  };

  std::vector<PhOscMessage> head;
  if (!_impl->source.empty()) {
    head.push_back(message("source"));
    head.back().arguments.emplace_back(_impl->source);
  }
  head.push_back(message("alive"));
  for (const PhTuioThing &thing : things)
    head.back().arguments.emplace_back(thing.session);
  _impl->sequence = _impl->sequence == INT_MAX ? 1 : _impl->sequence + 1;
  PhOscMessage last = message("fseq");
  last.arguments.emplace_back(_impl->sequence);

  size_t around = 16 + sizeOf(last); // "#bundle", its time
  for (const PhOscMessage &one : head)
    around += sizeOf(one);

  // With very many the list of them all, which each packet has, is most of it
  // or more than fits: they are larger then, rather than one for each thing.
  largest = std::max(largest, around + largest / 2);

  const float dt = _impl->lastNs == 0
                       ? 0.0f
                       : static_cast<float>(nowNs - _impl->lastNs) * 1e-9f;
  _impl->lastNs = nowNs;
  std::map<int, Impl::Before> now;
  std::vector<std::string> packets;
  std::vector<PhOscMessage> bundle = head;
  size_t size = around;
  const auto finish = [&] {
    bundle.push_back(last);
    packets.push_back(phOscEncodeBundle(bundle));
    bundle = head;
    size = around;
  };
  for (PhTuioThing thing : things) {
    Impl::Before &its = now[thing.session];
    its.speed = thing.velocity.norm();
    its.angle = thing.angle;
    const auto known = _impl->before.find(thing.session);
    if (known != _impl->before.end() && dt > 0.0f) {
      const Impl::Before &was = known->second;
      thing.acceleration = (its.speed - was.speed) / dt;
      // The shorter way round.
      its.turning = std::remainder(thing.angle - was.angle, kTurn) / kTurn / dt;
      thing.turningAcceleration = (its.turning - was.turning) / dt;
    }
    thing.turning = its.turning;

    PhOscMessage set = message("set");
    const auto add = [&](std::initializer_list<float> values) {
      for (const float value : values)
        set.arguments.emplace_back(value);
    };
    set.arguments.emplace_back(thing.session);
    if (_impl->profile == PhTuioProfile::Objects)
      set.arguments.emplace_back(thing.marker);
    add({thing.position.x(), thing.position.y()});
    if (_impl->profile != PhTuioProfile::Cursors)
      add({thing.angle});
    if (_impl->profile == PhTuioProfile::Blobs)
      add({thing.size.x(), thing.size.y(), thing.area});
    add({thing.velocity.x(), thing.velocity.y()});
    if (_impl->profile != PhTuioProfile::Cursors)
      add({thing.turning});
    add({thing.acceleration});
    if (_impl->profile != PhTuioProfile::Cursors)
      add({thing.turningAcceleration});

    const size_t more = sizeOf(set);
    if (bundle.size() > head.size() && size + more > largest)
      finish();
    bundle.push_back(std::move(set));
    size += more;
  }
  finish();
  _impl->before = std::move(now);
  return packets;
}
