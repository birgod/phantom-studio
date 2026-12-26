#pragma once

#include <core/PhArrivalClock.hpp>
#include <network/PhEndpoint.hpp>
#include "PhRttrpm.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// A trackable, or one point of one, as it was last heard of, in a scene's axes.
struct PhRttrpmTracked {
  int id = 0; // its name when that is a number, else one it was given
  std::string name;
  PhVector3f position = PhVector3f::Zero();
  PhVector3f velocity = PhVector3f::Zero();
  bool hasVelocity = false; // it is sent
  PhQuaternionf rotation = PhQuaternionf::Identity();
  std::vector<std::string> zones;
  // The system sees it now. While it does not, the rest is how it last was.
  bool tracked = false;
  int64_t firstNs = 0; // when it was first heard of
  int64_t heardNs = 0; // and last
  int64_t timeNs = 0;  // when it was there, as near as can be told
};

// What the datagrams come to: one sender followed among those there may be, a
// number for each name, and who has not been heard of for a while. A point of a
// trackable is called by both, "Anna:2".
//
// Times are PhHostClock::now()'s, given by the caller.
class PhRttrpmTracking {
public:
  // One nobody mentions is no longer tracked after the first, and forgotten
  // after the second.
  static constexpr int64_t kLostNs = 250'000'000;
  static constexpr int64_t kForgottenNs = 1'000'000'000;
  // A sender this quiet is let go of.
  static constexpr int64_t kQuietNs = 1'000'000'000;

  void setSpace(const PhRttrpmSpace &space) { _space = space; }
  // The address of the sender to follow. Empty: the first heard.
  void setServer(const std::string &address);
  void reset();

  // True when a packet brought news, of those in `updated()`.
  bool take(std::string_view datagram, const PhEndpoint &from, int64_t nowNs);
  // Lets go of who went silent. True when one is lost or forgotten by it.
  bool expire(int64_t nowNs);

  // The trackables and the points, by name.
  const std::map<std::string, PhRttrpmTracked> &trackables() const {
    return _trackables;
  }
  const std::map<std::string, PhRttrpmTracked> &points() const {
    return _points;
  }
  const std::vector<std::string> &updated() const { return _updated; }
  const PhRttrpmTracked *find(const std::string &name) const;

  double rateHz() const { return _clock.rateHz(); }
  bool isFollowing() const { return !_following.empty(); }
  const std::string &following() const { return _following; }
  std::string others() const; // comma separated
  // One that sends something that is not read; empty: none.
  std::string lighting() const;
  std::string foreign() const;
  int64_t heardNs() const { return _heardNs; } // 0 never

private:
  struct Sender {
    PhRttrpmPacket::Kind kind = PhRttrpmPacket::Kind::Motion;
    int64_t heardNs = 0;
  };
  std::string anyOf(PhRttrpmPacket::Kind kind) const;
  int numberFor(const std::string &name);
  PhRttrpmTracked &entry(std::map<std::string, PhRttrpmTracked> &in,
                         const std::string &name, int id, int64_t nowNs);
  void apply(const PhRttrpmTrackable &said, int64_t nowNs, int64_t timeNs);
  void letGo();

  PhRttrpmSpace _space;
  std::string _wanted;
  std::map<std::string, Sender> _senders; // by address
  std::string _following;
  std::optional<uint32_t> _packet; // the last one's number
  int _late = 0;                   // packets in a row that were older
  std::map<std::string, PhRttrpmTracked> _trackables;
  std::map<std::string, PhRttrpmTracked> _points;
  // Kept while it runs: who comes back is who they were.
  std::map<std::string, int> _numbers;
  std::vector<std::string> _updated;
  PhArrivalClock _clock;
  int64_t _heardNs = 0;
};
