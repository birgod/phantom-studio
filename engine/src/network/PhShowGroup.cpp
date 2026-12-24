#include "network/PhShowGroup.hpp"

#include "core/PhClockFollower.hpp"
#include "core/PhHostClock.hpp"
#include "core/PhLog.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhIpAddress.hpp"
#include "network/PhUdpSocket.hpp"
#include "network/PhWebhookSignature.hpp"
#include "os/PhThread.hpp"

#include <algorithm>
#include <bit>
#include <chrono>
#include <cmath>
#include <cstring>
#include <format>
#include <map>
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
constexpr size_t kLongestText = 96;
constexpr size_t kSignature = 16;
constexpr size_t kMostPacket = 1200;
constexpr size_t kLongestPath = 512;
constexpr size_t kMostScenes = 256;
constexpr size_t kMostHeads = 1024; // of one scene

// What plays: anew when nothing of it changed, again after a change, and how
// soon it is gone when it is not said any more.
constexpr int64_t kPlaysNs = 250 * kMsNs;
constexpr int64_t kAgainNs[] = {20 * kMsNs, 60 * kMsNs};
constexpr int64_t kUnsaidNs = 2 * kSecondNs;
// A playhead this far from where it was to be has been moved. Sound is told by
// the block, so it wavers by one.
constexpr double kMovedBy = 0.04;

constexpr std::string_view kMagic = "PhSG\1";
enum class Kind : uint8_t { Ask = 1, Answer = 2, Lead = 3, Play = 4 };

// Kept to one organisation (RFC 2365), and picked by nobody else we know of.
PhIpAddress group() { return *PhIpAddress::fromString("239.255.80.72"); }

uint64_t randomId() {
  std::random_device random;
  uint64_t id = 0;
  while (id == 0)
    id = static_cast<uint64_t>(random()) << 32 | random();
  return id;
}

// Numbers low byte first, texts after their length.
class Writer {
public:
  explicit Writer(Kind kind) : _bytes(kMagic) { number(kind); }
  template <typename T> Writer &number(T value) {
    if constexpr (std::is_same_v<T, float>)
      return number(std::bit_cast<uint32_t>(value));
    else if constexpr (std::is_same_v<T, double>)
      return number(std::bit_cast<uint64_t>(value));
    else {
      auto bits = static_cast<uint64_t>(value);
      for (size_t i = 0; i < sizeof(T); ++i, bits >>= 8)
        _bytes += static_cast<char>(bits & 0xFF);
      return *this;
    }
  }
  // Never cut short, as a name may be: it would be another.
  Writer &path(std::string_view path) {
    number(static_cast<uint16_t>(path.size()));
    _bytes += path;
    return *this;
  }
  Writer &text(std::string_view text) {
    // Not in the middle of a character.
    size_t size = std::min(text.size(), kLongestText);
    while (size < text.size() && size > 0 &&
           (static_cast<unsigned char>(text[size]) & 0xC0) == 0x80)
      --size;
    number(static_cast<uint8_t>(size));
    _bytes += text.substr(0, size);
    return *this;
  }
  size_t size() const { return _bytes.size(); }
  std::string sign(const std::string &key) {
    _bytes +=
        phHmac(PhHmacAlgorithm::Sha256, key, _bytes).substr(0, kSignature);
    return std::move(_bytes);
  }

private:
  std::string _bytes;
};

class Reader {
public:
  Reader(std::string_view bytes) : _rest(bytes) {}
  template <typename T> T number() {
    if constexpr (std::is_same_v<T, float>)
      return std::bit_cast<float>(number<uint32_t>());
    else if constexpr (std::is_same_v<T, double>)
      return std::bit_cast<double>(number<uint64_t>());
    else {
      if (_rest.size() < sizeof(T)) {
        _isWhole = false;
        _rest = {};
        return T{};
      }
      uint64_t bits = 0;
      for (size_t i = 0; i < sizeof(T); ++i)
        bits |= static_cast<uint64_t>(static_cast<unsigned char>(_rest[i]))
                << (8 * i);
      _rest.remove_prefix(sizeof(T));
      return static_cast<T>(bits);
    }
  }
  std::string text() { return taken(number<uint8_t>()); }
  std::string path() { return taken(number<uint16_t>()); }
  bool isWhole() const { return _isWhole; }

private:
  std::string taken(size_t size) {
    if (_rest.size() < size) {
      _isWhole = false;
      return {};
    }
    std::string text(_rest.substr(0, size));
    _rest.remove_prefix(size);
    return text;
  }

  std::string_view _rest;
  bool _isWhole = true;
};

void write(Writer &packet, const PhShowCondition &condition) {
  packet.text(condition.project)
      .text(condition.version)
      .number(static_cast<uint16_t>(std::clamp(condition.scenes, 0, 65535)))
      .number(condition.fps)
      .number(condition.targetFps)
      .number(static_cast<uint8_t>(condition.isLate))
      .number(condition.dropped);
}
PhShowCondition conditionFrom(Reader &reader) {
  PhShowCondition condition;
  condition.project = reader.text();
  condition.version = reader.text();
  condition.scenes = reader.number<uint16_t>();
  condition.fps = reader.number<float>();
  condition.targetFps = reader.number<float>();
  condition.isLate = reader.number<uint8_t>() != 0;
  condition.dropped = reader.number<uint64_t>();
  return condition;
}

constexpr uint8_t kLoops = 0x10;
constexpr uint8_t kConducted = 0x20;
constexpr size_t kHeadSize = 8 + 1 + 4 + 8 + 8;

void write(Writer &packet, const PhShowPlayhead &head) {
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
    int64_t heardNs = 0;   // and when
    std::map<uint64_t, std::pair<PhShowPlayhead, int64_t>> heads;
  };
  std::map<uint64_t, Playing> playing; // by the scenes' keys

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
  Writer packet(Kind::Ask);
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
    packet.text(options.name);
    write(packet, condition);
  }
  const std::string signedPacket = packet.sign(key);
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
  case Kind::Lead: {
    const auto other = reader.number<uint64_t>();
    const std::string name = reader.text();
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
  machine.name = reader.text();
  machine.condition = conditionFrom(reader);
  if (!reader.isWhole() || machine.id == 0)
    return;
  machine.address = from.address().toString();
  Writer packet(Kind::Answer);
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
    packet.number(machine.id).number(number).number(id).text(options.name);
    write(packet, condition);
  }
  packet.number(options.contentOriginNs).number(gotNs).number(now());
  const std::string signedPacket = packet.sign(key);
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
  leader.name = reader.text();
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

void PhShowGroup::Impl::tellWhatPlays() {
  std::vector<PhEndpoint> to;
  std::vector<std::string> packets;
  {
    std::lock_guard lock(mutex);
    const int64_t here = now();
    for (const auto &[id, other] : others)
      if (other.machine.isPresent)
        to.push_back(other.at);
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
      size_t next = 0;
      do {
        Writer packet(Kind::Play);
        packet.number(id).number(++said).path(scene.path);
        packet.number(static_cast<uint8_t>(scene.state)).number(scene.run);
        packet.number(scene.atNs).number(scene.age);
        const size_t room =
            (kMostPacket - kSignature - 1 - packet.size()) / kHeadSize;
        const size_t count = std::min(room, scene.heads.size() - next);
        packet.number(static_cast<uint8_t>(count));
        for (const size_t end = next + count; next < end; ++next)
          write(packet, scene.heads[next]);
        packets.push_back(packet.sign(this->key));
      } while (next < scene.heads.size());
      // Said for the last time.
      if (scene.state == PhShowScene::State::Closed &&
          one.again >= std::size(kAgainNs))
        each = playing.erase(each);
      else
        ++each;
    }
  }
  for (const std::string &packet : packets)
    for (const PhEndpoint &one : to)
      socket.sendTo(packet.data(), packet.size(), one);
}

void PhShowGroup::Impl::hearWhatPlays(Reader &reader, int64_t gotNs) {
  const auto from = reader.number<uint64_t>();
  const auto number = reader.number<uint32_t>();
  PhShowScene scene;
  scene.path = reader.path();
  scene.key = phShowKey(scene.path);
  const auto state = reader.number<uint8_t>();
  scene.run = reader.number<uint64_t>();
  scene.atNs = reader.number<int64_t>();
  scene.age = reader.number<double>();
  for (size_t left = reader.number<uint8_t>(); left > 0; --left) {
    const auto head = headFrom(reader);
    if (!head)
      return;
    scene.heads.push_back(*head);
  }
  if (!reader.isWhole() || !std::isfinite(scene.age) ||
      state > static_cast<uint8_t>(PhShowScene::State::Closed))
    return;
  scene.state = static_cast<PhShowScene::State>(state);

  std::lock_guard lock(mutex);
  if (this->state != PhShowGroupState::Following || from != leaderId)
    return;
  if (!playing.contains(scene.key) && playing.size() >= kMostScenes)
    return;
  Playing &one = playing[scene.key];
  // Packets may overtake each other, and somebody may have kept one.
  if (one.heardNs != 0 && static_cast<int32_t>(number - one.number) <= 0)
    return;
  one.number = number;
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
    PH_LOG_WARN("Show Group: nothing is heard from '{}' any more; going on "
                "alone",
                others[leaderId].machine.name);
  }
  if (!leads())
    std::erase_if(playing, [&](const auto &one) {
      return here - one.second.heardNs > kUnsaidNs;
    });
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
        everywhere(Writer(Kind::Lead).number(id).text(options.name).sign(key));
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
    if (leads())
      tellWhatPlays();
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
        _impl->playing.size() < kMostScenes)
      _impl->playing[scene.key].scene = scene;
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
