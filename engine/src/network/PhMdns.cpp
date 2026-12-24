#include "network/PhMdns.hpp"

#include "core/PhLog.hpp"
#include "core/PhString.hpp"
#include "network/PhEndpoint.hpp"
#include "network/PhUdpSocket.hpp"

#include <algorithm>
#include <atomic>
#include <chrono>
#include <format>
#include <mutex>
#include <optional>
#include <random>
#include <stop_token>
#include <thread>
#include <utility>

namespace {

using namespace std::chrono_literals;
using Clock = std::chrono::steady_clock;
using Name = std::vector<std::string>; // its labels

constexpr uint16_t kPort = 5353;
constexpr size_t kMostInLabel = 63;
// Others that are remembered: whoever is on the network can make them up.
constexpr size_t kMostFound = 256;
// Records that name the host live shorter than the others (RFC 6762, 10).
constexpr uint32_t kHostSeconds = 120;
constexpr uint32_t kOtherSeconds = 4500;
// One who is no part of Multicast DNS is not to keep them for long.
constexpr uint32_t kDirectSeconds = 10;

enum Type : uint16_t { A = 1, Ptr = 12, Txt = 16, Srv = 33, Any = 255 };
constexpr uint16_t kInternet = 1;
// Of an answer: it replaces all of this name and type. Of a question: the
// answer may come to the one who asks alone.
constexpr uint16_t kTopBit = 0x8000;
constexpr uint16_t kResponse = 0x8400; // and authoritative

PhEndpoint group() {
  return PhEndpoint(*PhIpAddress::fromString("224.0.0.251"), kPort);
}

bool isSame(const Name &a, const Name &b) {
  return std::ranges::equal(a, b, [](const auto &x, const auto &y) {
    return PhString::equalsIgnoreCase(x, y);
  });
}

// "_oscjson._tcp" as its labels, under .local.
Name typeName(const std::string &type) {
  Name name;
  size_t start = 0;
  while (start < type.size()) {
    const size_t end = std::min(type.find('.', start), type.size());
    if (end > start)
      name.push_back(type.substr(start, end - start));
    start = end + 1;
  }
  name.emplace_back("local");
  return name;
}

Name nameOf(const PhMdnsService &service) {
  Name name = typeName(service.type);
  name.insert(name.begin(), service.name);
  return name;
}

// At most `most` bytes of it, no character cut in two.
std::string shortened(std::string text, size_t most) {
  if (text.size() <= most)
    return text;
  while (most > 0 && (static_cast<unsigned char>(text[most]) & 0xC0) == 0x80)
    --most;
  text.resize(most);
  return text;
}

struct Question {
  Name name;
  uint16_t type = 0;
};
struct Record {
  Name name;
  uint16_t type = 0;
  uint32_t seconds = 0;
  Name target; // of a PTR or an SRV
  uint16_t port = 0;
  std::string data; // of the others
};
struct Packet {
  uint16_t id = 0;
  bool isResponse = false;
  std::vector<Question> questions;
  std::vector<Record> records;
};

class Reader {
public:
  explicit Reader(std::string_view data) : _data(data) {}

  uint16_t u16() {
    const unsigned high = byte();
    return static_cast<uint16_t>(high << 8 | byte());
  }
  uint32_t u32() {
    const uint32_t high = u16();
    return high << 16 | u16();
  }
  Name name() { return nameAt(_at, 0); }
  void skipTo(size_t at) {
    if (at > _data.size())
      _bad = true;
    else
      _at = at;
  }
  size_t at() const { return _at; }
  bool isBad() const { return _bad; }

private:
  unsigned byte() {
    if (_at >= _data.size()) {
      _bad = true;
      return 0;
    }
    return static_cast<unsigned char>(_data[_at++]);
  }
  // Leaves `at` behind the name. What a name goes on with elsewhere in the
  // packet is followed a few times only: it may lead back to itself.
  Name nameAt(size_t &at, int jumps) {
    Name name;
    while (!_bad) {
      if (at >= _data.size() || name.size() > 64)
        break;
      const auto length = static_cast<unsigned char>(_data[at++]);
      if (length == 0)
        return name;
      if ((length & 0xC0) == 0xC0) {
        if (at >= _data.size() || jumps >= 16)
          break;
        size_t rest = (length & 0x3Fu) << 8;
        rest |= static_cast<unsigned char>(_data[at++]);
        for (std::string &label : nameAt(rest, jumps + 1))
          name.push_back(std::move(label));
        return name;
      }
      if (length > kMostInLabel || at + length > _data.size())
        break;
      name.emplace_back(_data.substr(at, length));
      at += length;
    }
    _bad = true;
    return {};
  }

  std::string_view _data;
  size_t _at = 0;
  bool _bad = false;
};

std::optional<Packet> read(std::string_view data) {
  Reader in(data);
  Packet packet;
  packet.id = in.u16();
  packet.isResponse = in.u16() & 0x8000;
  const uint16_t questions = in.u16();
  unsigned records = in.u16();
  records += in.u16();
  records += in.u16();
  for (unsigned i = 0; i < questions && !in.isBad(); ++i) {
    Question question{in.name(), in.u16()};
    in.u16();
    packet.questions.push_back(std::move(question));
  }
  for (unsigned i = 0; i < records && !in.isBad(); ++i) {
    Record record;
    record.name = in.name();
    record.type = in.u16();
    in.u16();
    record.seconds = in.u32();
    const size_t length = in.u16();
    const size_t end = in.at() + length;
    if (record.type == Srv) {
      in.u32(); // priority and weight
      record.port = in.u16();
    }
    if (record.type == Srv || record.type == Ptr)
      record.target = in.name();
    else
      record.data = data.substr(in.at(), length);
    in.skipTo(end);
    packet.records.push_back(std::move(record));
  }
  if (in.isBad())
    return std::nullopt;
  return packet;
}

class Writer {
public:
  std::string out;

  void u16(uint16_t value) {
    out.push_back(static_cast<char>(value >> 8));
    out.push_back(static_cast<char>(value & 0xff));
  }
  void u32(uint32_t value) {
    u16(static_cast<uint16_t>(value >> 16));
    u16(static_cast<uint16_t>(value & 0xffff));
  }
  void name(const Name &name) {
    for (const std::string &label : name) {
      const std::string text = shortened(label, kMostInLabel);
      out.push_back(static_cast<char>(text.size()));
      out += text;
    }
    out.push_back('\0');
  }
};

// Records, and how many of them there are.
class Records {
public:
  Records(bool direct, bool leaving) : _direct(direct), _leaving(leaving) {}

  // `own` is one that nobody else has a record of this name and type beside.
  void add(const Name &name, Type type, uint32_t seconds, bool own,
           const std::string &data) {
    Writer w;
    w.name(name);
    w.u16(type);
    w.u16(own && !_direct ? kInternet | kTopBit : kInternet);
    w.u32(_leaving ? 0 : _direct ? std::min(seconds, kDirectSeconds) : seconds);
    w.u16(static_cast<uint16_t>(data.size()));
    w.out += data;
    // Asked for twice, it is said once.
    if (std::ranges::find(_records, w.out) == _records.end())
      _records.push_back(std::move(w.out));
  }
  void addPointer(const Name &from, const Name &to) {
    Writer data;
    data.name(to);
    add(from, Ptr, kOtherSeconds, false, data.out);
  }
  void addService(const PhMdnsService &service, const Name &host, bool srv,
                  bool txt) {
    const Name name = nameOf(service);
    if (srv) {
      Writer data;
      data.u32(0); // priority and weight
      data.u16(service.port);
      data.name(host);
      add(name, Srv, kHostSeconds, true, data.out);
    }
    if (txt) {
      std::string data;
      for (const std::string &text : service.text) {
        const std::string line = shortened(text, 255);
        data.push_back(static_cast<char>(line.size()));
        data += line;
      }
      if (data.empty())
        data.push_back('\0');
      add(name, Txt, kOtherSeconds, true, data);
    }
  }
  void addHost(const Name &host, const PhIpAddress &address) {
    if (address.family() == PhIpAddress::Family::IPv4)
      add(host, A, kHostSeconds, true,
          std::string(reinterpret_cast<const char *>(address.bytes().data()),
                      4));
  }

  size_t count() const { return _records.size(); }
  void writeTo(Writer &w) const {
    for (const std::string &record : _records)
      w.out += record;
  }

private:
  bool _direct;
  bool _leaving;
  std::vector<std::string> _records;
};

void writeHead(Writer &w, uint16_t id, uint16_t flags, size_t questions,
               size_t answers, size_t authorities) {
  w.u16(id);
  w.u16(flags);
  w.u16(static_cast<uint16_t>(questions));
  w.u16(static_cast<uint16_t>(answers));
  w.u16(static_cast<uint16_t>(authorities));
  w.u16(0);
}

} // namespace

PhMdnsResponder::PhMdnsResponder(std::string host,
                                 std::vector<PhMdnsService> services)
    : _host(std::move(host)), _services(std::move(services)) {
  for (PhMdnsService &service : _services)
    service.name = shortened(service.name, kMostInLabel);
}

std::string PhMdnsResponder::probe() const {
  // What it is going to be goes along, for one who probes for the same name.
  Records planned(false, false);
  for (const PhMdnsService &service : _services)
    planned.addService(service, {_host, "local"}, true, false);
  Writer w;
  writeHead(w, 0, 0, _services.size(), 0, planned.count());
  for (const PhMdnsService &service : _services) {
    w.name(nameOf(service));
    w.u16(Any);
    w.u16(kInternet);
  }
  planned.writeTo(w);
  return std::move(w.out);
}

std::string PhMdnsResponder::announcement(const PhIpAddress &address,
                                          bool leaving) const {
  const Name host = {_host, "local"};
  Records records(false, leaving);
  for (const PhMdnsService &service : _services) {
    records.addPointer(typeName(service.type), nameOf(service));
    records.addService(service, host, true, true);
  }
  records.addHost(host, address);
  Writer w;
  writeHead(w, 0, kResponse, 0, records.count(), 0);
  records.writeTo(w);
  return std::move(w.out);
}

std::string PhMdnsResponder::answer(std::string_view packet,
                                    const PhIpAddress &address,
                                    bool direct) const {
  const auto query = read(packet);
  if (!query || query->isResponse)
    return {};
  const Name host = {_host, "local"};
  const Name allTypes = {"_services", "_dns-sd", "_udp", "local"};
  const auto isKnown = [&](const Name &from, const Name &to) {
    return std::ranges::any_of(query->records, [&](const Record &known) {
      return known.type == Ptr && known.seconds >= kOtherSeconds / 2 &&
             isSame(known.name, from) && isSame(known.target, to);
    });
  };

  Records records(direct, false);
  bool isAbout = false;
  for (const Question &question : query->questions) {
    const auto asks = [&](Type type) {
      return question.type == type || question.type == Any;
    };
    if (isSame(question.name, host) && asks(A)) {
      records.addHost(host, address);
      isAbout = true;
    }
    for (const PhMdnsService &service : _services) {
      const Name type = typeName(service.type);
      const Name name = nameOf(service);
      if (asks(Ptr) && isSame(question.name, allTypes) &&
          !isKnown(allTypes, type))
        records.addPointer(allTypes, type);
      if (asks(Ptr) && isSame(question.name, type) && !isKnown(type, name)) {
        records.addPointer(type, name);
        // All it takes to use it, not to be asked again for each.
        records.addService(service, host, true, true);
        isAbout = true;
      }
      if (isSame(question.name, name) && (asks(Srv) || asks(Txt))) {
        records.addService(service, host, asks(Srv), asks(Txt));
        isAbout = true;
      }
    }
  }
  if (records.count() == 0)
    return {};
  if (isAbout)
    records.addHost(host, address);

  Writer w;
  writeHead(w, direct ? query->id : 0, kResponse,
            direct ? query->questions.size() : 0, records.count(), 0);
  if (direct)
    for (const Question &question : query->questions) {
      w.name(question.name);
      w.u16(question.type);
      w.u16(kInternet);
    }
  records.writeTo(w);
  return std::move(w.out);
}

bool PhMdnsResponder::yield(std::string_view packet) {
  const auto said = read(packet);
  if (!said || !said->isResponse)
    return false;
  const Name host = {_host, "local"};
  bool any = false;
  for (PhMdnsService &service : _services) {
    const Name name = nameOf(service);
    if (std::ranges::none_of(said->records, [&](const Record &record) {
          return record.type == Srv && record.seconds > 0 &&
                 isSame(record.name, name) &&
                 !(isSame(record.target, host) && record.port == service.port);
        }))
      continue;
    // "Show" becomes "Show (2)", and that "Show (3)".
    int number = 2;
    std::string base = service.name;
    if (const size_t open = base.rfind(" (");
        open != std::string::npos && base.ends_with(')')) {
      const std::string digits = base.substr(open + 2, base.size() - open - 3);
      if (!digits.empty() && digits.size() < 6 &&
          std::ranges::all_of(digits,
                              [](char c) { return c >= '0' && c <= '9'; })) {
        number = std::stoi(digits) + 1;
        base.resize(open);
      }
    }
    const std::string end = std::format(" ({})", number);
    service.name = shortened(base, kMostInLabel - end.size()) + end;
    any = true;
  }
  return any;
}

struct PhMdnsAdvertiser::Impl {
  mutable std::mutex mutex;
  PhMdnsResponder responder;
  PhIpAddress only;
  std::atomic<bool> announced{false};
  std::jthread thread;

  // Of its own, not the machine's: the system answers for that one, and two
  // that do would keep taking each other's addresses away.
  static std::string hostName() {
    std::random_device random;
    return std::format("phantom-{:08x}", static_cast<uint32_t>(random()));
  }

  Impl(std::vector<PhMdnsService> services, PhIpAddress only)
      : responder(hostName(), std::move(services)), only(std::move(only)) {}

  std::vector<PhIpAddress> networks() const {
    return only.isValid() ? std::vector{only}
                          : PhUdpSocket::multicastInterfaces();
  }

  void run(std::stop_token stop);
};

void PhMdnsAdvertiser::Impl::run(std::stop_token stop) {
  PhUdpSocket socket;
  std::vector<PhIpAddress> on;
  std::vector<char> buffer(9000); // the most there may be in one
  // Three probes, then said twice.
  constexpr int kProbes = 3;
  constexpr int kSteps = kProbes + 2;
  int step = 0;
  bool hasWarned = false;
  Clock::time_point nextStep = Clock::now();
  Clock::time_point nextLook = nextStep;

  const auto sayTo = [&](const PhIpAddress &network, const std::string &what) {
    if (socket.setMulticastInterface(network))
      socket.sendTo(what.data(), what.size(), group());
  };
  while (!stop.stop_requested()) {
    const auto now = Clock::now();
    if (now >= nextLook) {
      nextLook = now + 5s;
      if (!socket.isOpen()) {
        if (!socket.bind(PhEndpoint(PhIpAddress::any(), kPort))) {
          socket.close();
          if (!std::exchange(hasWarned, true))
            PH_LOG_WARN("mDNS: UDP port {} cannot be had; others will not find "
                        "what is served here by themselves.",
                        kPort);
        } else {
          socket.setBlocking(false);
          socket.setMulticastHops(255);
        }
      }
      // A cable was plugged in, or another network joined.
      const auto present = networks();
      if (socket.isOpen() && present != on) {
        for (const PhIpAddress &network : present)
          if (std::ranges::find(on, network) == on.end())
            socket.joinMulticast(group().address(), network);
        for (const PhIpAddress &network : on)
          if (std::ranges::find(present, network) == present.end())
            socket.leaveMulticast(group().address(), network);
        on = present;
        step = 0;
        nextStep = now;
      }
    }
    if (!socket.isOpen()) {
      std::this_thread::sleep_for(50ms);
      continue;
    }
    if (step < kSteps && now >= nextStep && !on.empty()) {
      const bool isProbe = step < kProbes;
      {
        std::lock_guard lock(mutex);
        for (const PhIpAddress &network : on)
          sayTo(network,
                isProbe ? responder.probe() : responder.announcement(network));
      }
      announced = !isProbe;
      ++step;
      nextStep = now + (isProbe ? 250ms : 1000ms);
    }
    if (!socket.waitReadable(50ms))
      continue;
    PhEndpoint from;
    long size = 0;
    while (!stop.stop_requested() &&
           (size = socket.receiveFrom(buffer.data(), buffer.size(), from)) >
               0) {
      const std::string_view packet(buffer.data(), static_cast<size_t>(size));
      std::lock_guard lock(mutex);
      if (responder.yield(packet)) {
        announced = false;
        step = 0;
        nextStep = Clock::now();
        continue;
      }
      // Not before it is sure of its names.
      if (step <= kProbes)
        continue;
      if (from.port() != kPort) {
        const PhIpAddress here =
            only.isValid() ? only : PhUdpSocket::localAddressTo(from.address());
        const std::string answer = responder.answer(packet, here, true);
        if (!answer.empty())
          socket.sendTo(answer.data(), answer.size(), from);
        continue;
      }
      for (const PhIpAddress &network : on)
        if (const std::string answer = responder.answer(packet, network);
            !answer.empty())
          sayTo(network, answer);
    }
  }
  if (announced) {
    std::lock_guard lock(mutex);
    for (const PhIpAddress &network : on)
      sayTo(network, responder.announcement(network, true));
  }
}

PhMdnsAdvertiser::PhMdnsAdvertiser(std::vector<PhMdnsService> services,
                                   PhIpAddress only)
    : _impl(std::make_unique<Impl>(std::move(services), std::move(only))) {
  _impl->thread = std::jthread(
      [impl = _impl.get()](std::stop_token stop) { impl->run(stop); });
}

PhMdnsAdvertiser::~PhMdnsAdvertiser() {
  _impl->thread.request_stop();
  _impl->thread.join();
}

bool PhMdnsAdvertiser::isAnnounced() const { return _impl->announced; }

std::vector<std::string> PhMdnsAdvertiser::names() const {
  std::lock_guard lock(_impl->mutex);
  std::vector<std::string> names;
  for (const PhMdnsService &service : _impl->responder.services())
    names.push_back(service.name);
  return names;
}

// ── Finding ────────────────────────────────────────────────────────────────

std::string PhMdnsFound::value(std::string_view key) const {
  for (const std::string &line : text) {
    const size_t equals = line.find('=');
    if (equals != std::string::npos &&
        PhString::equalsIgnoreCase(line.substr(0, equals), key))
      return line.substr(equals + 1);
  }
  return {};
}

struct PhMdnsFinder::Impl {
  struct Service {
    Name name;
    Name host; // empty before it is known
    uint16_t port = 0;
    std::vector<std::string> text;
    PhIpAddress from;
  };
  struct Host {
    Name name;
    PhIpAddress address;
  };
  Name type;
  std::vector<Service> services;
  std::vector<Host> hosts;

  // One of the type: its own label, before the type's.
  bool isOfType(const Name &name) const {
    return name.size() == type.size() + 1 &&
           isSame(Name(name.begin() + 1, name.end()), type);
  }
  Service *serviceOf(const Name &name, const PhIpAddress &from) {
    const auto it = std::ranges::find_if(
        services, [&](const Service &each) { return isSame(each.name, name); });
    if (it != services.end())
      return &*it;
    if (services.size() >= kMostFound)
      return nullptr;
    return &services.emplace_back(Service{name, {}, 0, {}, from});
  }
};

PhMdnsFinder::PhMdnsFinder(const std::string &type)
    : _impl(std::make_unique<Impl>()) {
  _impl->type = typeName(type);
}

PhMdnsFinder::~PhMdnsFinder() = default;

std::string PhMdnsFinder::question(uint16_t id) const {
  std::vector<std::pair<Name, Type>> asked = {{_impl->type, Ptr}};
  // As many as go into a packet that needs no taking apart.
  for (const auto &service : _impl->services)
    if (service.host.empty() && asked.size() < 10)
      asked.emplace_back(service.name, Any);
  Writer w;
  writeHead(w, id, 0, asked.size(), 0, 0);
  for (const auto &[name, type] : asked) {
    w.name(name);
    w.u16(type);
    w.u16(kInternet);
  }
  return std::move(w.out);
}

void PhMdnsFinder::take(std::string_view packet, const PhIpAddress &from) {
  const auto said = read(packet);
  if (!said || !said->isResponse)
    return;
  for (const Record &record : said->records) {
    const bool isPointer = record.type == Ptr;
    const Name &name = isPointer ? record.target : record.name;
    if (record.type == A) {
      if (record.data.size() != 4)
        continue;
      const PhIpAddress address = PhIpAddress::fromBytes(
          PhIpAddress::Family::IPv4,
          reinterpret_cast<const uint8_t *>(record.data.data()));
      const auto it = std::ranges::find_if(
          _impl->hosts, [&](const auto &h) { return isSame(h.name, name); });
      // The first it has: with several, that of the network it was asked on.
      if (it == _impl->hosts.end() && _impl->hosts.size() < kMostFound)
        _impl->hosts.push_back({name, address});
      continue;
    }
    if ((!isPointer && record.type != Srv && record.type != Txt) ||
        (isPointer && !isSame(record.name, _impl->type)) ||
        !_impl->isOfType(name))
      continue;
    if (record.seconds == 0) { // it says goodbye
      std::erase_if(_impl->services,
                    [&](const auto &s) { return isSame(s.name, name); });
      continue;
    }
    Impl::Service *service = _impl->serviceOf(name, from);
    if (!service)
      continue;
    if (record.type == Srv) {
      service->host = record.target;
      service->port = record.port;
    } else if (record.type == Txt) {
      service->text.clear();
      for (size_t at = 0; at < record.data.size();) {
        const size_t length = static_cast<unsigned char>(record.data[at]);
        if (length > 0)
          service->text.push_back(record.data.substr(at + 1, length));
        at += 1 + length;
      }
    }
  }
}

std::vector<PhMdnsFound> PhMdnsFinder::found() const {
  std::vector<PhMdnsFound> all;
  for (const auto &service : _impl->services) {
    if (service.host.empty())
      continue;
    PhMdnsFound one;
    one.name = service.name.front();
    for (const std::string &label : service.host)
      one.host += (one.host.empty() ? "" : ".") + label;
    const auto host = std::ranges::find_if(_impl->hosts, [&](const auto &h) {
      return isSame(h.name, service.host);
    });
    one.address = host != _impl->hosts.end() ? host->address : service.from;
    one.port = service.port;
    one.text = service.text;
    all.push_back(std::move(one));
  }
  std::ranges::sort(all, {}, &PhMdnsFound::name);
  return all;
}

std::vector<PhMdnsFound> phMdnsFind(const std::string &type,
                                    std::chrono::milliseconds during,
                                    std::stop_token stop,
                                    const PhIpAddress &only) {
  // From a port of its own, so that the answers come here alone: the port of
  // Multicast DNS may be another program's.
  PhUdpSocket socket;
  if (!socket.bind(PhEndpoint(PhIpAddress::any(), 0)))
    return {};
  socket.setBlocking(false);
  socket.setMulticastHops(255);
  const auto networks =
      only.isValid() ? std::vector{only} : PhUdpSocket::multicastInterfaces();
  std::random_device random;
  const auto id = static_cast<uint16_t>(random());

  PhMdnsFinder finder(type);
  std::vector<char> buffer(9000);
  const auto end = Clock::now() + during;
  auto nextQuestion = Clock::now();
  auto pause = 250ms; // a question or its answer may be lost
  while (!stop.stop_requested() && Clock::now() < end) {
    if (Clock::now() >= nextQuestion) {
      const std::string question = finder.question(id);
      for (const PhIpAddress &network : networks)
        if (socket.setMulticastInterface(network))
          socket.sendTo(question.data(), question.size(), group());
      nextQuestion += pause;
      pause *= 2;
    }
    if (!socket.waitReadable(20ms))
      continue;
    PhEndpoint from;
    long size = 0;
    while (!stop.stop_requested() && Clock::now() < end &&
           (size = socket.receiveFrom(buffer.data(), buffer.size(), from)) > 0)
      finder.take({buffer.data(), static_cast<size_t>(size)}, from.address());
  }
  return finder.found();
}
