#include "network/PhShowGroup.hpp"

#include "PhEngine.hpp"
#include "core/PhClockFollower.hpp"
#include "core/PhHostClock.hpp"
#include "core/PhLog.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhShowBytes.hpp"
#include "network/PhUdpSocket.hpp"
#include "network/PhWebhookSignature.hpp"
#include "os/PhThread.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <cmath>
#include <cstring>
#include <format>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <random>
#include <string_view>
#include <thread>
#include <utility>

namespace {

using namespace std::chrono_literals;

constexpr int64_t kMsNs = 1'000'000;
constexpr int64_t kSecondNs = 1'000'000'000;

// Quickly at first, to know the clock soon.
constexpr int kQuickQuestions = 20;
constexpr int64_t kQuickNs = 50 * kMsNs;
constexpr int64_t kSteadyNs = 250 * kMsNs;
constexpr int64_t kLookingNs = 500 * kMsNs;
constexpr int64_t kAnnounceNs = kSecondNs;
constexpr int64_t kLookAroundNs = 5 * kSecondNs; // for networks come and gone
// How long a machine may say nothing before it is taken to be gone, and one
// that is gone is still listed.
constexpr int64_t kGoneNs = 3 * kSecondNs;
constexpr int64_t kForgetNs = 600 * kSecondNs;

constexpr size_t kMostMachines = 256;
constexpr size_t kSignature = 16;
constexpr size_t kMostPacket = 1200;
constexpr size_t kLongestPath = 512;
constexpr size_t kMostScenes = 256;
constexpr size_t kMostHeads = 1024; // of one scene
constexpr size_t kMostValues = 1024;
constexpr size_t kValuesPart = 1100; // of one, in a packet
constexpr size_t kMostParts = PhShowGroup::kLongestValues / kValuesPart + 1;
static_assert(kMostParts <= 255);

// What plays: anew when nothing of it changed, again after a change, and how
// soon it is gone when it is not said any more.
constexpr int64_t kPlaysNs = 250 * kMsNs;
constexpr int64_t kAgainNs[] = {20 * kMsNs, 60 * kMsNs};
constexpr int64_t kUnsaidNs = 2 * kSecondNs;
// A playhead this far from where it was to be has been moved. Sound is told by
// the block, so it wavers by one.
constexpr double kMovedBy = 0.04;

constexpr std::string_view kMagic = "PhSG\1";
enum class Kind : uint8_t {
  Ask = 1,
  Answer = 2,
  Lead = 3,
  Play = 4,
  Values = 5
};

// Kept to one organisation (RFC 2365), and picked by nobody else we know of.
PhIpAddress group() { return *PhIpAddress::fromString("239.255.80.72"); }

uint64_t randomId() {
  std::random_device random;
  uint64_t id = 0;
  while (id == 0)
    id = static_cast<uint64_t>(random()) << 32 | random();
  return id;
}

using Reader = PhShowReader;

PhShowWriter begun(Kind kind) {
  PhShowWriter packet(kMagic);
  packet.number(kind);
  return packet;
}
std::string sealed(const PhShowWriter &packet, const std::string &key) {
  const std::string &bytes = packet.bytes();
  return bytes +
         phHmac(PhHmacAlgorithm::Sha256, key, bytes).substr(0, kSignature);
}

void write(PhShowWriter &packet, const PhShowCondition &condition) {
  packet.name(condition.project)
      .name(condition.version)
      .number(static_cast<uint16_t>(std::clamp(condition.scenes, 0, 65535)))
      .number(condition.fps)
      .number(condition.targetFps)
      .number(static_cast<uint8_t>(condition.isLate))
      .number(condition.dropped);
}
PhShowCondition conditionFrom(Reader &reader) {
  PhShowCondition condition;
  condition.project = reader.name();
  condition.version = reader.name();
  condition.scenes = reader.number<uint16_t>();
  condition.fps = reader.number<float>();
  condition.targetFps = reader.number<float>();
  condition.isLate = reader.number<uint8_t>() != 0;
  condition.dropped = reader.number<uint64_t>();
  return condition;
}

constexpr uint8_t kInFlow = 0x80; // beside the state of a scene
constexpr uint8_t kLoops = 0x10;
constexpr uint8_t kConducted = 0x20;
constexpr size_t kHeadSize = 8 + 1 + 4 + 8 + 8;
// Header: magic, kind, id, number, path length and text, state, run, atNs,
// age, part, count.
constexpr size_t kPlayHeaderRoom =
    kMagic.size() + 1 + 8 + 4 + 2 + kLongestPath + 1 + 8 + 8 + 8 + 1 + 1;
constexpr size_t kLeastHeadsPerPacket =
    (kMostPacket - kSignature - kPlayHeaderRoom) / kHeadSize;
constexpr size_t kMostPlayParts =
    (kMostHeads + kLeastHeadsPerPacket - 1) / kLeastHeadsPerPacket;
static_assert(kMostPlayParts <= 64);

void write(PhShowWriter &packet, const PhShowPlayhead &head) {
  packet.number(head.key)
      .number(static_cast<uint8_t>(static_cast<uint8_t>(head.state) |
                                   (head.loop ? kLoops : 0) |
                                   (head.isConducted ? kConducted : 0)))
      .number(head.rate)
      .number(head.atNs)
      .number(head.position);
}
std::optional<PhShowPlayhead> headFrom(Reader &reader) {
  PhShowPlayhead head;
  head.key = reader.number<uint64_t>();
  const auto how = reader.number<uint8_t>();
  head.loop = (how & kLoops) != 0;
  head.isConducted = (how & kConducted) != 0;
  head.state = static_cast<PhPlaybackState>(how & 0x0F);
  head.rate = reader.number<float>();
  head.atNs = reader.number<int64_t>();
  head.position = reader.number<double>();
  if (!reader.isWhole() || head.state > PhPlaybackState::Ended ||
      !std::isfinite(head.rate) || !std::isfinite(head.position))
    return std::nullopt;
  return head;
}

// Whether `now` is what `before` was to become.
bool goesOn(const PhShowPlayhead &before, const PhShowPlayhead &now) {
  return before.key == now.key && before.state == now.state &&
         before.isConducted == now.isConducted && before.loop == now.loop &&
         before.rate == now.rate &&
         (now.isConducted ||
          std::abs(before.positionAt(now.atNs) - now.position) < kMovedBy);
}
bool goesOn(const PhShowScene &before, const PhShowScene &now) {
  return before.state == now.state && before.run == now.run &&
         before.isInFlow == now.isInFlow &&
         std::ranges::equal(
             before.heads, now.heads,
             [](const PhShowPlayhead &a, const PhShowPlayhead &b) {
               return goesOn(a, b);
             });
}

bool isOurs(std::string_view packet) {
  return packet.size() > kMagic.size() + kSignature &&
         packet.starts_with(kMagic);
}

// What it says, once it is known to come from the group.
std::optional<std::string_view> opened(std::string_view packet,
                                       const std::string &key) {
  const std::string_view body = packet.substr(0, packet.size() - kSignature);
  const std::string right =
      phHmac(PhHmacAlgorithm::Sha256, key, body).substr(0, kSignature);
  if (!phConstantTimeEqual(packet.substr(body.size()), right))
    return std::nullopt;
  return body.substr(kMagic.size());
}

} // namespace

struct PhShowGroup::Impl {
  Options options;
  std::string key;
  const uint64_t id = randomId();
  std::jthread thread;

  struct Known {
    PhShowMachine machine;
    PhEndpoint at;
    uint32_t question = 0;
    int64_t heardNs = 0;
  };

  mutable std::mutex mutex;
  PhShowGroupState state = PhShowGroupState::Off;
  std::string problem;
  PhShowCondition condition;
  // The followers, to a leader; the leader alone, to a follower. By their id.
  std::map<uint64_t, Known> others;
  // One that cannot be of the group, or leads it too: said for a while.
  std::string stranger;
  int64_t strangerNs = 0;
  PhClockFollower clock;
  int64_t leaderOriginNs = 0;

  // The leader's scenes: its own to tell, or as it told them.
  struct Playing {
    PhShowScene scene;
    PhShowScene said;      // when it last went out
    bool isChanged = true; // since
    size_t again = 0;      // how often it was said since it changed
    int64_t nextNs = 0;    // when it is to be said again
    uint32_t number = 0;   // of what was last heard
    uint64_t parts = 0;    // of that number, already heard
    int64_t heardNs = 0;   // and when
    std::map<uint64_t, std::pair<PhShowPlayhead, int64_t>> heads;
  };
  std::map<uint64_t, Playing> playing; // by the scenes' keys

  // The values all machines have in common, likewise.
  struct Shared {
    std::shared_ptr<const std::string> bytes;
    uint32_t revision = 0;
    bool isChanged = true;
    size_t again = 0;
    int64_t nextNs = 0;
    int64_t heardNs = 0;
    // The next ones, on their way in parts.
    uint32_t coming = 0;
    std::vector<std::optional<std::string>> parts;
  };
  std::map<uint64_t, Shared> shared;
  std::atomic<uint64_t> sharedChanges{0};
  uint32_t revisions = 0; // of all that this leader shared

  // The thread's own.
  PhUdpSocket socket;
  std::vector<PhIpAddress> networks;
  PhEndpoint told; // where the leader is said to be
  int64_t nextLook = 0;
  uint32_t question = 0;
  std::map<uint32_t, int64_t> asked; // questions on their way, and when
  uint64_t leaderId = 0;
  int quick = 0;
  uint32_t said = 0; // what plays, how many times

  int64_t now() const {
    return options.clock ? options.clock() : PhHostClock::now();
  }
  bool leads() const { return options.role == PhShowRole::Leader; }

  void set(PhShowGroupState to, std::string why = {}) {
    std::lock_guard lock(mutex);
    state = to;
    problem = std::move(why);
  }
  void sayOf(std::string what) {
    std::lock_guard lock(mutex);
    if (stranger != what)
      PH_LOG_WARN("Show Group: {}", what);
    stranger = std::move(what);
    strangerNs = now();
  }

  void run(std::stop_token stop);
  bool open();
  void lookAround();
  void everywhere(const std::string &packet);
  void findTold();
  void ask();
  void hear(std::string_view packet, const PhEndpoint &from, int64_t gotNs);
  void answer(Reader &reader, const PhEndpoint &from, int64_t gotNs);
  void learn(Reader &reader, const PhEndpoint &from, int64_t gotNs);
  void keepLists();
  void tellWhatPlays();
  void hearWhatPlays(Reader &reader, int64_t gotNs);
  void tellValues();
  void hearValues(Reader &reader, int64_t gotNs);
  void send(const std::vector<std::string> &packets);
  PhShowScene known(const Playing &one, int64_t hereNs) const;
};

bool PhShowGroup::Impl::open() {
  // A leader is where it is looked for. Followers are anywhere, so that several
  // can be on one machine, and one beside its leader.
  if (!socket.bind(PhEndpoint(PhIpAddress::any(),
                              leads() ? static_cast<uint16_t>(options.port)
                                      : uint16_t{0}))) {
    socket.close();
    set(PhShowGroupState::Failed,
        std::format("UDP port {} cannot be had", options.port));
    return false;
  }
  socket.setBlocking(false);
  socket.setMulticastHops(1);
  return true;
}

void PhShowGroup::Impl::lookAround() {
  std::vector<PhIpAddress> present = PhUdpSocket::multicastInterfaces();
  if (present == networks)
    return;
  if (leads()) {
    for (const PhIpAddress &network : present)
      if (std::ranges::find(networks, network) == networks.end())
        socket.joinMulticast(group(), network);
    for (const PhIpAddress &network : networks)
      if (std::ranges::find(present, network) == present.end())
        socket.leaveMulticast(group(), network);
  }
  networks = std::move(present);
}

void PhShowGroup::Impl::everywhere(const std::string &packet) {
  const PhEndpoint to(group(), static_cast<uint16_t>(options.port));
  for (const PhIpAddress &network : networks)
    if (socket.setMulticastInterface(network))
      socket.sendTo(packet.data(), packet.size(), to);
}

// Apart from asking: it may take seconds, which would count as the answer's.
void PhShowGroup::Impl::findTold() {
  if (options.leader.empty() || leads())
    return;
  const auto found =
      PhIpAddress::resolve(options.leader, PhIpAddress::Family::IPv4);
  if (found.empty())
    sayOf(std::format("the leader '{}' is not known on this network",
                      options.leader));
  else
    told = PhEndpoint(found.front(), static_cast<uint16_t>(options.port));
}

void PhShowGroup::Impl::ask() {
  PhEndpoint to;
  PhShowWriter packet = begun(Kind::Ask);
  {
    std::lock_guard lock(mutex);
    if (state == PhShowGroupState::Following && others.contains(leaderId))
      to = others[leaderId].at;
    const int64_t here = now();
    packet.number(id).number(++question);
    packet.number(clock.isKnown()
                      ? static_cast<float>(clock.uncertaintyNs(here)) * 1e-6f
                      : -1.0f);
    packet.number(clock.isKnown()
                      ? static_cast<float>(clock.roundTripNs()) * 1e-6f
                      : -1.0f);
    packet.name(options.name);
    write(packet, condition);
  }
  const std::string signedPacket = sealed(packet, key);
  while (asked.size() > 64)
    asked.erase(asked.begin());
  asked[question] = now();
  if (to.isValid()) {
    socket.sendTo(signedPacket.data(), signedPacket.size(), to);
    return;
  }
  everywhere(signedPacket);
  const auto port = static_cast<uint16_t>(options.port);
  // On this very machine, which may be on no network at all.
  const PhEndpoint here(PhIpAddress::loopback(), port);
  socket.sendTo(signedPacket.data(), signedPacket.size(), here);
  if (told.isValid())
    socket.sendTo(signedPacket.data(), signedPacket.size(), told);
}

void PhShowGroup::Impl::hear(std::string_view packet, const PhEndpoint &from,
                             int64_t gotNs) {
  if (!isOurs(packet))
    return;
  const auto body = opened(packet, key);
  if (!body) {
    sayOf(std::format("{} is in a group with another passphrase",
                      from.address().toString()));
    return;
  }
  Reader reader(*body);
  switch (reader.number<Kind>()) {
  case Kind::Ask:
    if (leads())
      answer(reader, from, gotNs);
    break;
  case Kind::Answer:
    if (!leads())
      learn(reader, from, gotNs);
    break;
  case Kind::Play:
    if (!leads())
      hearWhatPlays(reader, gotNs);
    break;
  case Kind::Values:
    if (!leads())
      hearValues(reader, gotNs);
    break;
  case Kind::Lead: {
    const auto other = reader.number<uint64_t>();
    const std::string name = reader.name();
    if (leads() && reader.isWhole() && other != id)
      sayOf(std::format("'{}' ({}) leads this group too: only one may", name,
                        from.address().toString()));
    break;
  }
  }
}

// To a follower, from its leader.
void PhShowGroup::Impl::answer(Reader &reader, const PhEndpoint &from,
                               int64_t gotNs) {
  PhShowMachine machine;
  machine.id = reader.number<uint64_t>();
  const auto number = reader.number<uint32_t>();
  machine.clockMs = reader.number<float>();
  machine.roundTripMs = reader.number<float>();
  machine.name = reader.name();
  machine.condition = conditionFrom(reader);
  if (!reader.isWhole() || machine.id == 0)
    return;
  machine.address = from.address().toString();
  PhShowWriter packet = begun(Kind::Answer);
  {
    std::lock_guard lock(mutex);
    const auto known = others.find(machine.id);
    if (known == others.end() && others.size() >= kMostMachines)
      return;
    // The same question by another way is answered, too: that way may be the
    // only one back. An older one is a packet somebody kept.
    if (known != others.end() &&
        static_cast<int32_t>(number - known->second.question) < 0)
      return;
    if (known == others.end()) {
      PH_LOG_INFO("Show Group: '{}' ({}) follows", machine.name,
                  machine.address);
      // One started anew: not listed as gone as well.
      std::erase_if(others, [&](const auto &other) {
        return other.second.machine.name == machine.name &&
               other.second.machine.address == machine.address &&
               gotNs - other.second.heardNs > kGoneNs;
      });
    }
    others[machine.id] = {machine, from, number, gotNs};
    packet.number(machine.id).number(number).number(id).name(options.name);
    write(packet, condition);
  }
  packet.number(options.contentOriginNs).number(gotNs).number(now());
  const std::string signedPacket = sealed(packet, key);
  socket.sendTo(signedPacket.data(), signedPacket.size(), from);
}

// From the leader, to a follower.
void PhShowGroup::Impl::learn(Reader &reader, const PhEndpoint &from,
                              int64_t gotNs) {
  const auto to = reader.number<uint64_t>();
  const auto number = reader.number<uint32_t>();
  PhShowMachine leader;
  leader.id = reader.number<uint64_t>();
  leader.role = PhShowRole::Leader;
  leader.name = reader.name();
  leader.condition = conditionFrom(reader);
  const auto origin = reader.number<int64_t>();
  const auto itGot = reader.number<int64_t>();
  const auto itSaid = reader.number<int64_t>();
  // Only what answers a question that is still open.
  const auto question = asked.find(number);
  if (!reader.isWhole() || to != id || question == asked.end())
    return;
  std::lock_guard lock(mutex);
  const bool following = state == PhShowGroupState::Following;
  if (leader.id != leaderId) {
    if (following) {
      stranger = std::format("both '{}' and '{}' lead this group: only one may",
                             others[leaderId].machine.name, leader.name);
      strangerNs = gotNs;
      return;
    }
    // Another clock altogether.
    others.clear();
    playing.clear();
    shared.clear();
    ++sharedChanges;
    clock.reset();
    leaderId = leader.id;
    quick = kQuickQuestions;
    PH_LOG_INFO("Show Group: following '{}' ({})", leader.name,
                from.address().toString());
  } else if (!following) {
    PH_LOG_INFO("Show Group: '{}' is there again", leader.name);
  }
  clock.note(question->second, itGot, itSaid, gotNs);
  asked.erase(question);
  leaderOriginNs = origin;
  leader.address = from.address().toString();
  leader.clockMs = 0.0;
  others[leader.id] = {leader, from, number, gotNs};
  state = PhShowGroupState::Following;
}

// To all that follow.
void PhShowGroup::Impl::send(const std::vector<std::string> &packets) {
  if (packets.empty())
    return;
  std::vector<PhEndpoint> to;
  {
    std::lock_guard lock(mutex);
    for (const auto &[id, other] : others)
      if (other.machine.isPresent)
        to.push_back(other.at);
  }
  for (const std::string &packet : packets)
    for (const PhEndpoint &one : to)
      socket.sendTo(packet.data(), packet.size(), one);
}

void PhShowGroup::Impl::tellWhatPlays() {
  std::vector<std::string> packets;
  {
    std::lock_guard lock(mutex);
    const int64_t here = now();
    for (auto each = playing.begin(); each != playing.end();) {
      Playing &one = each->second;
      if (std::exchange(one.isChanged, false)) {
        one.again = 0;
        one.nextNs = here;
      }
      if (here < one.nextNs) {
        ++each;
        continue;
      }
      one.nextNs =
          here +
          (one.again < std::size(kAgainNs) ? kAgainNs[one.again++] : kPlaysNs);
      one.said = one.scene;
      const PhShowScene &scene = one.scene;
      // As many at a time as go into one packet, each of which stands alone.
      // All parts of one send share a number so reordering cannot drop them.
      const uint32_t number = ++said;
      size_t part = 0;
      size_t next = 0;
      do {
        PhShowWriter packet = begun(Kind::Play);
        packet.number(id).number(number).text(scene.path);
        packet
            .number(static_cast<uint8_t>(static_cast<uint8_t>(scene.state) |
                                         (scene.isInFlow ? kInFlow : 0)))
            .number(scene.run);
        packet.number(scene.atNs).number(scene.age);
        packet.number(static_cast<uint8_t>(part++));
        const size_t room =
            (kMostPacket - kSignature - 1 - packet.size()) / kHeadSize;
        const size_t count = std::min(room, scene.heads.size() - next);
        packet.number(static_cast<uint8_t>(count));
        for (const size_t end = next + count; next < end; ++next)
          write(packet, scene.heads[next]);
        packets.push_back(sealed(packet, this->key));
      } while (next < scene.heads.size());
      // Said for the last time.
      if (scene.state == PhShowScene::State::Closed &&
          one.again >= std::size(kAgainNs))
        each = playing.erase(each);
      else
        ++each;
    }
  }
  send(packets);
}

void PhShowGroup::Impl::tellValues() {
  std::vector<std::string> packets;
  {
    std::lock_guard lock(mutex);
    const int64_t here = now();
    for (auto &[name, one] : shared) {
      if (std::exchange(one.isChanged, false)) {
        one.again = 0;
        one.nextNs = here;
      }
      if (here < one.nextNs)
        continue;
      one.nextNs =
          here +
          (one.again < std::size(kAgainNs) ? kAgainNs[one.again++] : kPlaysNs);
      const std::string_view bytes = *one.bytes;
      const size_t parts = (bytes.size() + kValuesPart - 1) / kValuesPart;
      for (size_t part = 0; part < parts; ++part)
        packets.push_back(
            sealed(begun(Kind::Values)
                       .number(id)
                       .number(name)
                       .number(one.revision)
                       .number(static_cast<uint8_t>(part))
                       .number(static_cast<uint8_t>(parts))
                       .text(bytes.substr(part * kValuesPart, kValuesPart)),
                   this->key));
    }
  }
  send(packets);
}

void PhShowGroup::Impl::hearValues(Reader &reader, int64_t gotNs) {
  const auto from = reader.number<uint64_t>();
  const auto name = reader.number<uint64_t>();
  const auto revision = reader.number<uint32_t>();
  const size_t part = reader.number<uint8_t>();
  const size_t parts = reader.number<uint8_t>();
  std::string bytes = reader.text();
  if (!reader.isWhole() || part >= parts || parts > kMostParts)
    return;
  std::lock_guard lock(mutex);
  if (state != PhShowGroupState::Following || from != leaderId)
    return;
  if (!shared.contains(name) && shared.size() >= kMostValues)
    return;
  Shared &one = shared[name];
  if (one.bytes && revision == one.revision) {
    one.heardNs = gotNs;
    return;
  }
  // Older than what is there, or than what is on its way.
  if ((one.bytes && static_cast<int32_t>(revision - one.revision) < 0) ||
      (!one.parts.empty() && static_cast<int32_t>(revision - one.coming) < 0))
    return;
  if (revision != one.coming || one.parts.size() != parts) {
    one.coming = revision;
    one.parts.assign(parts, std::nullopt);
  }
  one.parts[part] = std::move(bytes);
  one.heardNs = gotNs;
  if (!std::ranges::all_of(one.parts,
                           [](const auto &each) { return each.has_value(); }))
    return;
  std::string whole;
  for (const auto &each : one.parts)
    whole += *each;
  one.parts.clear();
  one.bytes = std::make_shared<const std::string>(std::move(whole));
  one.revision = revision;
  ++sharedChanges;
  // It may say when something is to be, and that is soon.
  PhEngine::instance().wake();
}

void PhShowGroup::Impl::hearWhatPlays(Reader &reader, int64_t gotNs) {
  const auto from = reader.number<uint64_t>();
  const auto number = reader.number<uint32_t>();
  PhShowScene scene;
  scene.path = reader.text();
  scene.key = phShowKey(scene.path);
  const auto how = reader.number<uint8_t>();
  scene.isInFlow = (how & kInFlow) != 0;
  const auto state = static_cast<uint8_t>(how & ~kInFlow);
  scene.run = reader.number<uint64_t>();
  scene.atNs = reader.number<int64_t>();
  scene.age = reader.number<double>();
  const size_t part = reader.number<uint8_t>();
  for (size_t left = reader.number<uint8_t>(); left > 0; --left) {
    const auto head = headFrom(reader);
    if (!head)
      return;
    scene.heads.push_back(*head);
  }
  if (!reader.isWhole() || !std::isfinite(scene.age) ||
      state > static_cast<uint8_t>(PhShowScene::State::Closed) ||
      part >= kMostPlayParts)
    return;
  scene.state = static_cast<PhShowScene::State>(state);

  std::lock_guard lock(mutex);
  if (this->state != PhShowGroupState::Following || from != leaderId)
    return;
  if (!playing.contains(scene.key) && playing.size() >= kMostScenes)
    return;
  Playing &one = playing[scene.key];
  const int32_t order = static_cast<int32_t>(number - one.number);
  const uint64_t bit = uint64_t{1} << part;
  // Packets of one snapshot may overtake each other; older snapshots and
  // repeated parts are dropped.
  if (one.heardNs != 0 && (order < 0 || (order == 0 && (one.parts & bit))))
    return;
  if (one.heardNs == 0 || order > 0) {
    one.number = number;
    one.parts = 0;
  }
  one.parts |= bit;
  one.heardNs = gotNs;
  if (one.scene.run != scene.run)
    one.heads.clear();
  for (const PhShowPlayhead &head : scene.heads)
    if (one.heads.size() < kMostHeads || one.heads.contains(head.key))
      one.heads[head.key] = {head, gotNs};
  scene.heads.clear();
  one.scene = std::move(scene);
}

// As it was last told, with the players it was not told of any more left out.
PhShowScene PhShowGroup::Impl::known(const Playing &one, int64_t hereNs) const {
  PhShowScene scene = one.scene;
  scene.heads.reserve(one.heads.size());
  for (const auto &[key, head] : one.heads)
    if (hereNs - head.second <= kUnsaidNs)
      scene.heads.push_back(head.first);
  return scene;
}

void PhShowGroup::Impl::keepLists() {
  std::lock_guard lock(mutex);
  const int64_t here = now();
  if (!stranger.empty() && here - strangerNs > 10 * kSecondNs)
    stranger.clear();
  if (leads()) {
    std::erase_if(others, [&](const auto &other) {
      return here - other.second.heardNs > kForgetNs;
    });
    for (auto &[id, other] : others) {
      const bool present = here - other.heardNs <= kGoneNs;
      if (!present && other.machine.isPresent)
        PH_LOG_WARN("Show Group: nothing is heard from '{}' ({}) any more",
                    other.machine.name, other.machine.address);
      other.machine.isPresent = present;
    }
  } else if (state == PhShowGroupState::Following &&
             here - others[leaderId].heardNs > kGoneNs) {
    state = PhShowGroupState::Alone;
    playing.clear();
    shared.clear();
    ++sharedChanges;
    PH_LOG_WARN("Show Group: nothing is heard from '{}' any more; going on "
                "alone",
                others[leaderId].machine.name);
  }
  if (!leads()) {
    const auto isUnsaid = [&](const auto &one) {
      return here - one.second.heardNs > kUnsaidNs;
    };
    std::erase_if(playing, isUnsaid);
    if (std::erase_if(shared, isUnsaid) > 0)
      ++sharedChanges;
  }
}

void PhShowGroup::Impl::run(std::stop_token stop) {
  PhThread::setCurrentThreadName("ShowGroup");
  // A question that is late to be sent, or an answer to be read, is one that
  // says little of the clock.
  PhThread::setCurrentThreadPunctual();
  std::vector<char> buffer(kMostPacket);
  int64_t next = 0;
  while (!stop.stop_requested()) {
    const int64_t here = now();
    if (!socket.isOpen()) {
      if (here < nextLook) {
        std::this_thread::sleep_for(50ms);
        continue;
      }
      nextLook = here + kLookAroundNs;
      if (!open())
        continue;
      networks.clear();
      lookAround();
      findTold();
      set(leads() ? PhShowGroupState::Leading : PhShowGroupState::Looking);
    } else if (here >= nextLook) {
      nextLook = here + kLookAroundNs;
      lookAround();
      if (state != PhShowGroupState::Following) // written by this thread alone
        findTold();
    }
    if (here >= next) {
      keepLists();
      if (leads()) {
        everywhere(
            sealed(begun(Kind::Lead).number(id).name(options.name), key));
        next = here + kAnnounceNs;
      } else {
        ask();
        const bool following = [&] {
          std::lock_guard lock(mutex);
          return state == PhShowGroupState::Following;
        }();
        next = here + (!following                 ? kLookingNs
                       : quick > 0 && quick-- > 0 ? kQuickNs
                                                  : kSteadyNs);
      }
    }
    if (leads()) {
      tellWhatPlays();
      tellValues();
    }
    // What starts to play is not kept waiting: a leader looks often.
    const auto wait = std::chrono::milliseconds(
        std::clamp<int64_t>((next - now()) / kMsNs, 1, leads() ? 4 : 50));
    if (!socket.waitReadable(wait))
      continue;
    PhEndpoint from;
    // Not for ever, where somebody sends without end.
    for (int i = 0; i < 256; ++i) {
      const long size = socket.receiveFrom(buffer.data(), buffer.size(), from);
      const int64_t gotNs = now();
      if (size <= 0)
        break;
      hear({buffer.data(), static_cast<size_t>(size)}, from, gotNs);
    }
  }
}

PhShowGroup::PhShowGroup(Options options) : _impl(std::make_unique<Impl>()) {
  _impl->options = std::move(options);
  const auto &given = _impl->options;
  if (given.role == PhShowRole::Off)
    return;
  if (given.passphrase.empty()) {
    _impl->set(PhShowGroupState::Failed, "It needs a passphrase");
    return;
  }
  if (given.port < 1 || given.port > 65535) {
    _impl->set(PhShowGroupState::Failed, "There is no such port");
    return;
  }
  _impl->key = phSha256("phantom show group\n" + given.passphrase);
  if (_impl->leads())
    _impl->leaderOriginNs = given.contentOriginNs;
  else
    _impl->state = PhShowGroupState::Looking;
  _impl->thread = std::jthread(
      [impl = _impl.get()](std::stop_token stop) { impl->run(stop); });
}

PhShowGroup::~PhShowGroup() {
  if (_impl->thread.joinable()) {
    _impl->thread.request_stop();
    _impl->thread.join();
  }
}

bool PhShowGroup::leads() const { return _impl->leads(); }

PhShowGroupState PhShowGroup::state() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->state;
}

std::string PhShowGroup::problem() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->problem.empty() ? _impl->stranger : _impl->problem;
}

void PhShowGroup::setCondition(const PhShowCondition &condition) {
  std::lock_guard lock(_impl->mutex);
  _impl->condition = condition;
}

std::vector<PhShowMachine> PhShowGroup::machines() const {
  std::vector<PhShowMachine> all;
  if (_impl->options.role == PhShowRole::Off)
    return all;
  std::lock_guard lock(_impl->mutex);
  const int64_t here = _impl->now();
  PhShowMachine own;
  own.id = _impl->id;
  own.name = _impl->options.name;
  own.role = _impl->options.role;
  own.isHere = true;
  own.condition = _impl->condition;
  if (_impl->leads())
    own.clockMs = 0.0;
  else if (_impl->clock.isKnown()) {
    own.clockMs = static_cast<double>(_impl->clock.uncertaintyNs(here)) * 1e-6;
    own.roundTripMs = static_cast<double>(_impl->clock.roundTripNs()) * 1e-6;
  }
  all.push_back(own);
  for (const auto &[id, other] : _impl->others) {
    all.push_back(other.machine);
    all.back().heardAgo =
        static_cast<double>(std::max<int64_t>(0, here - other.heardNs)) * 1e-9;
    if (!_impl->leads())
      all.back().isPresent = _impl->state == PhShowGroupState::Following;
  }
  std::stable_sort(all.begin() + 1, all.end(),
                   [](const PhShowMachine &a, const PhShowMachine &b) {
                     return a.name < b.name;
                   });
  for (auto &one : all) {
    const auto sameName = [&](const PhShowMachine &other) {
      return other.id != one.id && other.isPresent && other.name == one.name;
    };
    if (!one.isPresent)
      continue;
    if (one.name.empty())
      one.remark = "It has no name";
    else if (std::ranges::any_of(all, sameName))
      one.remark = "Another machine has this name";
    else if (!one.isHere && one.condition.version != own.condition.version)
      one.remark = "It runs version " + one.condition.version;
    else if (!one.isHere && one.condition.project != own.condition.project)
      one.remark =
          one.condition.project.empty()
              ? "It has no project open"
              : "It has another project open: " + one.condition.project;
  }
  return all;
}

bool PhShowGroup::isClockKnown() const {
  std::lock_guard lock(_impl->mutex);
  return _impl->leads() ? _impl->state == PhShowGroupState::Leading
                        : _impl->clock.isKnown();
}

int64_t PhShowGroup::leaderTime(int64_t hereNs) const {
  std::lock_guard lock(_impl->mutex);
  return _impl->clock.isKnown() ? _impl->clock.there(hereNs) : hereNs;
}

std::optional<double> PhShowGroup::contentSeconds(int64_t hereNs) const {
  std::lock_guard lock(_impl->mutex);
  if (!_impl->leads() && !_impl->clock.isKnown())
    return std::nullopt;
  const int64_t there =
      _impl->clock.isKnown() ? _impl->clock.there(hereNs) : hereNs;
  return static_cast<double>(there - _impl->leaderOriginNs) * 1e-9;
}

void PhShowGroup::publish(const PhShowScene &scene) {
  if (!_impl->leads() || scene.path.size() > kLongestPath)
    return;
  std::lock_guard lock(_impl->mutex);
  const auto found = _impl->playing.find(scene.key);
  if (found == _impl->playing.end()) {
    if (scene.state != PhShowScene::State::Closed &&
        _impl->playing.size() < kMostScenes) {
      Impl::Playing &added = _impl->playing[scene.key];
      added.scene = scene;
      if (added.scene.heads.size() > kMostHeads)
        added.scene.heads.resize(kMostHeads);
    }
    return;
  }
  Impl::Playing &one = found->second;
  one.scene = scene;
  if (one.scene.heads.size() > kMostHeads)
    one.scene.heads.resize(kMostHeads);
  one.isChanged = one.isChanged || !goesOn(one.said, one.scene);
}

std::vector<PhShowScene> PhShowGroup::scenes() const {
  std::vector<PhShowScene> all;
  if (_impl->leads())
    return all;
  std::lock_guard lock(_impl->mutex);
  const int64_t here = _impl->now();
  for (const auto &[key, one] : _impl->playing)
    all.push_back(_impl->known(one, here));
  return all;
}

std::optional<PhShowScene> PhShowGroup::scene(uint64_t key) const {
  if (_impl->leads())
    return std::nullopt;
  std::lock_guard lock(_impl->mutex);
  const auto found = _impl->playing.find(key);
  if (found == _impl->playing.end())
    return std::nullopt;
  return _impl->known(found->second, _impl->now());
}

bool PhShowGroup::share(uint64_t key, std::string bytes) {
  if (!_impl->leads() || bytes.size() > kLongestValues)
    return false;
  std::lock_guard lock(_impl->mutex);
  if (bytes.empty()) {
    _impl->shared.erase(key);
    return true;
  }
  const auto found = _impl->shared.find(key);
  if (found != _impl->shared.end() && *found->second.bytes == bytes)
    return true;
  if (found == _impl->shared.end() && _impl->shared.size() >= kMostValues)
    return false;
  Impl::Shared &one = _impl->shared[key];
  one.bytes = std::make_shared<const std::string>(std::move(bytes));
  one.revision = ++_impl->revisions;
  one.isChanged = true;
  return true;
}

std::vector<PhShowValues> PhShowGroup::shared() const {
  std::vector<PhShowValues> all;
  std::lock_guard lock(_impl->mutex);
  for (const auto &[key, one] : _impl->shared)
    if (one.bytes)
      all.push_back({key, one.revision, one.bytes});
  return all;
}

uint64_t PhShowGroup::sharedChanges() const { return _impl->sharedChanges; }
