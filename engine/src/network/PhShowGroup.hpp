#pragma once

#include "network/PhShowPlayback.hpp"
#include "reflection/PhApi.hpp"

#include <cstdint>
#include <functional>
#include <memory>
#include <optional>
#include <string>
#include <vector>

// Several machines that play one show: one leads, the others follow it.
//
// Nobody waits for anybody. Each follower keeps finding out what the leader's
// clock says (PhClockFollower) and draws what belongs to that moment by itself,
// so a machine that is slow, or gone, is so alone; and one that hears nothing
// from its leader any more goes on by what it last knew of the clock.
//
// A follower asks some times a second, by UDP, and finds its leader by asking
// everybody on the network (multicast) or where it is told that one is. With
// each question it says how it is doing, which is how the leader knows them
// all. Every packet is signed with the group's passphrase: a machine without it
// is neither answered nor believed. What is in them can be read by all the
// network, though, so nothing secret is.
//
// What plays the leader tells of itself: at once when it changes, a few times
// over as a packet may be lost, and some times a second all the while, for one
// that has only just come.

enum class PhShowRole : uint8_t { Off, Leader, Follower };

// How a machine is doing, as it says itself.
struct PhShowCondition {
  std::string project;
  std::string version; // of the application
  int scenes = 0;      // that play
  float fps = 0.0f;    // of the slowest of them for what it should have
  float targetFps = 0.0f;
  bool isLate = false;  // one of them cannot keep up
  uint64_t dropped = 0; // frames its outputs went without

  bool operator==(const PhShowCondition &) const = default;
};

// One machine of the group.
struct PhShowMachine {
  uint64_t id = 0; // of this run of it
  std::string name;
  std::string address;
  PhShowRole role = PhShowRole::Follower;
  bool isHere = false;   // this very machine
  bool isPresent = true; // heard from within the last while
  double heardAgo = 0.0; // seconds
  // How far its clock may be from the leader's at the most, and what a question
  // and its answer take; negative while it is not known.
  double clockMs = -1.0;
  double roundTripMs = -1.0;
  PhShowCondition condition;
  // Followers that call themselves the same, another version, another project:
  // in words, empty when all is well.
  std::string remark;
};

// Where a follower is with its leader.
enum class PhShowGroupState : uint8_t {
  Off,
  Failed, // see PhShowGroup::problem()
  Leading,
  Looking, // for a leader; it goes by its own clock
  Following,
  Alone, // the leader is gone; it goes on by what it knew of its clock
};

// One thing the machines have in common (PhShowGroup::share).
struct PhShowValues {
  uint64_t key = 0;
  uint32_t revision = 0;
  std::shared_ptr<const std::string> bytes;
};

class PH_API PhShowGroup {
public:
  static constexpr int kDefaultPort = 8120;

  struct Options {
    PhShowRole role = PhShowRole::Off;
    std::string name;
    std::string passphrase;
    // Follower: where the leader is, by name or address. Empty: anywhere on the
    // networks this machine is on.
    std::string leader;
    int port = kDefaultPort;
    // This machine's clock, in nanoseconds; PhHostClock when unset. And, for
    // the leader, the moment its contents count from by that clock.
    std::function<int64_t()> clock;
    int64_t contentOriginNs = 0;
  };

  // Begins at once, on a thread of its own.
  explicit PhShowGroup(Options options);
  ~PhShowGroup();
  PhShowGroup(const PhShowGroup &) = delete;
  PhShowGroup &operator=(const PhShowGroup &) = delete;

  // All of these from any thread.
  bool leads() const;
  PhShowGroupState state() const;
  // What keeps it from working, or what a person should look into.
  std::string problem() const;
  // This one first, then the leader, then the others by name.
  std::vector<PhShowMachine> machines() const;
  void setCondition(const PhShowCondition &condition);

  // Whether it knows the leader's clock: always, for the leader itself.
  bool isClockKnown() const;
  // The leader's clock at `hereNs` of this machine's; `hereNs` itself while it
  // is not known.
  int64_t leaderTime(int64_t hereNs) const;
  // Since the leader's contents began: the same on every machine at the same
  // moment. Nothing while its clock is not known.
  std::optional<double> contentSeconds(int64_t hereNs) const;

  // The leader: how one of its scenes plays now. Told as often as it is known;
  // the group sends what is worth it. One that is `Closed` is forgotten.
  void publish(const PhShowScene &scene);
  // A follower: what its leader last said of its scenes, of each and of one.
  // None once it has been gone for a while: what plays then goes on by itself.
  std::vector<PhShowScene> scenes() const;
  std::optional<PhShowScene> scene(uint64_t key) const;

  // What the machines have in common besides, in bytes that mean something to
  // whoever shares them (PhShowVariables). The leader: as it is now, sent
  // when it is another than before; empty is not shared any more. False for
  // more than kLongestValues.
  static constexpr size_t kLongestValues = 64 * 1024;
  bool share(uint64_t key, std::string bytes);
  // A follower: the newest there is of each. Rises when any is another.
  std::vector<PhShowValues> shared() const;
  uint64_t sharedChanges() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
