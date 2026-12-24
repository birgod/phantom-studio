#pragma once

#include "network/PhIpAddress.hpp"
#include "reflection/PhApi.hpp"

#include <chrono>
#include <cstdint>
#include <memory>
#include <stop_token>
#include <string>
#include <string_view>
#include <vector>

// Letting others on the local network find a service of this machine by itself,
// and finding theirs (Multicast DNS, RFC 6762, and DNS-Based Service Discovery,
// RFC 6763): what Bonjour and Avahi do. IPv4 only.

struct PhMdnsService {
  // What a person sees in a list, any text of up to 63 bytes.
  std::string name;
  std::string type; // "_oscjson._tcp"
  uint16_t port = 0;
  std::vector<std::string> text; // "key=value"
};

// What to say, and what to answer: the packets, without the sockets.
class PH_API PhMdnsResponder {
public:
  // `host` is what the machine is called here, without the ".local".
  PhMdnsResponder(std::string host, std::vector<PhMdnsService> services);

  // Under the names they have now.
  const std::vector<PhMdnsService> &services() const { return _services; }

  // Asks whether somebody has the names already.
  std::string probe() const;
  // That they are there, at `address`; or, `leaving`, that they no longer are.
  std::string announcement(const PhIpAddress &address,
                           bool leaving = false) const;
  // Empty when the packet asks for nothing there is here, or says that it knows
  // it. `direct` is for one who asked from a port of its own, who is no part of
  // Multicast DNS and is answered as by any name server.
  std::string answer(std::string_view packet, const PhIpAddress &address,
                     bool direct = false) const;
  // Another name ("Show (2)") for each service that the packet says is
  // somebody else's. Whether there was one.
  bool yield(std::string_view packet);

private:
  std::string _host;
  std::vector<PhMdnsService> _services;
};

// Says that services are there on every network this machine is on, for as long
// as it lives, on a thread of its own.
class PH_API PhMdnsAdvertiser {
public:
  // `only` is the address of the one network to say it on; all when unset.
  explicit PhMdnsAdvertiser(std::vector<PhMdnsService> services,
                            PhIpAddress only = {});
  ~PhMdnsAdvertiser();
  PhMdnsAdvertiser(const PhMdnsAdvertiser &) = delete;
  PhMdnsAdvertiser &operator=(const PhMdnsAdvertiser &) = delete;

  // Whether they have been said to be there, and under what names.
  bool isAnnounced() const;
  std::vector<std::string> names() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

// A service somebody else says is there. Anyone on the network can say so.
struct PH_API PhMdnsFound {
  std::string name; // what a person sees in a list
  std::string host; // "studio.local"
  PhIpAddress address;
  uint16_t port = 0;
  std::vector<std::string> text; // "key=value"

  // Of `key` in the text, whatever its case; empty when it is not there.
  std::string value(std::string_view key) const;
  bool operator==(const PhMdnsFound &) const = default;
};

// What to ask, and what the answers come to: the packets, without the sockets.
class PH_API PhMdnsFinder {
public:
  explicit PhMdnsFinder(const std::string &type); // "_oscjson._tcp"
  ~PhMdnsFinder();
  PhMdnsFinder(const PhMdnsFinder &) = delete;
  PhMdnsFinder &operator=(const PhMdnsFinder &) = delete;

  // Who is of the type; and more of those that said no more than their name.
  std::string question(uint16_t id = 0) const;
  // A packet that `from` sent, whatever it is.
  void take(std::string_view packet, const PhIpAddress &from);
  // Those it is known of where they are, by name.
  std::vector<PhMdnsFound> found() const;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};

// Asks on every network this machine is on, and listens for as long as
// `during`: a second does for all but the slowest. `only` is the address of the
// one network to ask on; all when unset. Not on the main thread.
PH_API std::vector<PhMdnsFound> phMdnsFind(const std::string &type,
                                           std::chrono::milliseconds during,
                                           std::stop_token stop = {},
                                           const PhIpAddress &only = {});
