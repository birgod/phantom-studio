#pragma once

#include <core/PhArrivalClock.hpp>
#include <network/PhEndpoint.hpp>
#include "PhPsn.hpp"

#include <cstdint>
#include <map>
#include <optional>
#include <string>
#include <utility>
#include <vector>

// A tracker as it was last heard of.
struct PhPsnTracked {
  int id = 0;
  std::string name; // "" until its server said
  PhVector3f position = PhVector3f::Zero();
  PhVector3f velocity = PhVector3f::Zero();
  bool hasVelocity = false; // it is sent
  PhQuaternionf rotation = PhQuaternionf::Identity();
  // The server sees it now. While it does not, the rest is how it last was.
  bool tracked = false;
  int64_t firstNs = 0;      // when it was first heard of
  int64_t heardNs = 0;      // and last
  int64_t timeNs = 0;       // when it was there, as near as can be told
  int64_t deviceTimeNs = 0; // the same on the server's clock
};

// What the datagrams of a PosiStageNet network come to: frames put together
// from their packets, one server followed among those there may be, names from
// the packets that carry them, and who has not been heard of for a while.
//
// Times are PhHostClock::now()'s, given by the caller.
class PhPsnTracking {
public:
  // A tracker nobody mentions is no longer tracked after the first, and
  // forgotten after the second. A server may leave one out of some frames.
  static constexpr int64_t kLostNs = 250'000'000;
  static constexpr int64_t kForgottenNs = 1'000'000'000;
  // A server this quiet is let go of.
  static constexpr int64_t kQuietNs = 1'000'000'000;

  // Which server to follow: its name or its address. Empty: the first heard.
  void setServer(const std::string &server);
  void reset();

  // True when the trackers are as a new frame says, those in `updated()`.
  bool take(std::string_view datagram, const PhEndpoint &from, int64_t nowNs);
  // Lets go of who went silent. True when a tracker is lost or forgotten by it.
  bool expire(int64_t nowNs);

  const std::map<int, PhPsnTracked> &trackers() const { return _trackers; }
  const std::vector<int> &updated() const { return _updated; }
  const PhPsnTracked *find(const PhPsnTrackerKey &key) const;

  // Frames a second, 0 until there is a rhythm.
  double rateHz() const { return _clock.rateHz(); }
  bool isFollowing() const { return !_following.empty(); }
  // The followed server as a person knows it: 'Stage' (10.0.0.5).
  std::string following() const;
  // The others there are, comma separated.
  std::string others() const;
  // The address of one that speaks version 1 only; empty: none.
  std::string old() const;
  // When anything was last heard; 0 never.
  int64_t heardNs() const { return _heardNs; }

private:
  struct Server {
    std::string address;
    std::string system;
    std::map<int, std::string> names;
    bool sendsData = false;
    bool isOld = false;
    int64_t heardNs = 0;
  };
  // A server may send its names from another port than its positions.
  const Server *namesOf(const std::string &key) const;
  std::string nameOf(const std::string &key) const;
  bool isWanted(const std::string &key) const;
  void applyNames();
  void apply(int64_t nowNs);
  bool takeFrame(PhPsnPacket packet, int64_t nowNs);
  void letGo();

  std::string _wanted;
  std::map<std::string, Server> _servers; // by address and port
  std::string _following;
  std::map<int, PhPsnTracked> _trackers;
  std::vector<int> _updated;
  PhArrivalClock _clock;
  int64_t _heardNs = 0;

  // The frame its packets are being collected of.
  struct Frame {
    int id = -1;
    int packets = 0;
    int got = 0;
    uint64_t timestampUs = 0; // its newest packet's
    // What each packet can be told from its double by, one that came by two
    // networks: when it was sent and the first tracker in it.
    std::vector<std::pair<uint64_t, int>> parts;
    std::vector<std::pair<PhPsnTracker, uint64_t>> trackers;
  };
  Frame _frame;
};
