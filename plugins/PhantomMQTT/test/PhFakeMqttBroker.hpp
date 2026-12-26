#pragma once

#include <network/PhEndpoint.hpp>
#include <network/PhIpAddress.hpp>
#include <network/PhTcpListener.hpp>
#include <network/PhTcpSocket.hpp>
#include <network/PhTlsStream.hpp>
#include "PhMqttPacket.hpp"

#include <chrono>
#include <list>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <set>
#include <string>
#include <thread>
#include <utility>
#include <vector>

// A broker for tests, on the loopback: any number of clients, retained
// messages, wills and logins. As some do, it sends a message once for each
// subscription that takes it. What a test turns on makes it a bad one.
class PhFakeMqttBroker {
public:
  std::string certFile; // with keyFile: TLS
  std::string keyFile;
  std::string user; // with password: a login is wanted
  std::string password;
  std::set<std::string> refusedFilters;
  size_t largest = 1 << 30; // a payload; the connection ends over a larger one

  PhFakeMqttBroker() {
    _listener.listen(PhEndpoint(PhIpAddress::loopback(), 0));
    _listener.setBlocking(false);
  }
  ~PhFakeMqttBroker() { stop(); }

  uint16_t port() const { return _listener.localEndpoint().port(); }

  void start() {
    _thread = std::jthread([this](std::stop_token stop) {
      while (!stop.stop_requested()) {
        if (!_listener.waitReadable(std::chrono::milliseconds(20)))
          continue;
        auto socket = _listener.accept();
        if (!socket)
          continue;
        std::lock_guard lock(_mutex);
        Client &client = _clients.emplace_back();
        client.stream.adopt(std::move(socket));
        client.thread = std::jthread([this, &client] { serve(client); });
      }
    });
  }
  void stop() {
    if (_thread.joinable()) {
      _thread.request_stop();
      _thread.join();
    }
    dropClients();
    _clients.clear(); // joins
  }
  // Ends every connection, as a network that fails does.
  void dropClients() {
    std::lock_guard lock(_mutex);
    for (Client &client : _clients)
      client.stream.shutdown();
  }

  // Published by another client.
  void publish(const PhMqttMessage &message) {
    std::lock_guard lock(_mutex);
    route(message);
  }
  // It takes what comes, and says nothing any more.
  void setSilent(bool silent) {
    std::lock_guard lock(_mutex);
    _silent = silent;
  }
  // Messages of QoS 1 are taken, but not acknowledged.
  void setAcknowledges(bool acknowledges) {
    std::lock_guard lock(_mutex);
    _acknowledges = acknowledges;
  }
  // What another client publishes just before the next subscription comes.
  void publishBeforeSubscribe(const PhMqttMessage &message) {
    std::lock_guard lock(_mutex);
    _beforeSubscribe = message;
  }

  std::vector<PhMqttMessage> published() const {
    std::lock_guard lock(_mutex);
    return _published;
  }
  // What it keeps, by topic.
  std::map<std::string, std::string> retained() const {
    std::lock_guard lock(_mutex);
    std::map<std::string, std::string> all;
    for (const auto &[topic, message] : _retained)
      all[topic] = message.payload;
    return all;
  }
  std::vector<PhMqttMessage> publishedTo(const std::string &topic) const {
    auto all = published();
    std::erase_if(all, [&](const auto &m) { return m.topic != topic; });
    return all;
  }
  // Every filter subscribed to so far, in order.
  std::vector<std::string> subscribes() const {
    std::lock_guard lock(_mutex);
    return _subscribes;
  }
  // Those the clients that are connected have.
  std::map<std::string, int> subscriptions() const {
    std::lock_guard lock(_mutex);
    std::map<std::string, int> all;
    for (const Client &client : _clients)
      if (client.accepted)
        all.insert(client.filters.begin(), client.filters.end());
    return all;
  }
  int logins() const {
    std::lock_guard lock(_mutex);
    return _logins;
  }
  int pings() const {
    std::lock_guard lock(_mutex);
    return _pings;
  }
  std::string lastConnect() const {
    std::lock_guard lock(_mutex);
    return _lastConnect;
  }

private:
  struct Client {
    PhTlsStream stream;
    bool accepted = false;
    std::map<std::string, int> filters;
    std::optional<PhMqttMessage> will;
    uint16_t lastId = 0;
    std::jthread thread; // last: it uses the others
  };

  static uint16_t number(const std::string &body, size_t at) {
    return static_cast<uint16_t>(static_cast<uint8_t>(body.at(at)) << 8 |
                                 static_cast<uint8_t>(body.at(at + 1)));
  }
  static std::string text(const std::string &body, size_t &at) {
    const size_t size = number(body, at);
    const std::string out = body.substr(at + 2, size);
    at += 2 + size;
    return out;
  }

  static bool read(PhTlsStream &stream, PhMqttPacket &packet) {
    uint8_t byte = 0;
    if (!stream.readExact(&byte, 1, PhTlsStream::kForever))
      return false;
    packet.type = static_cast<PhMqttPacketType>(byte >> 4);
    packet.flags = byte & 15;
    size_t size = 0;
    int shift = 0;
    do {
      if (!stream.readExact(&byte, 1, std::chrono::seconds(5)))
        return false;
      size |= static_cast<size_t>(byte & 0x7F) << shift;
      shift += 7;
    } while (byte & 0x80);
    packet.body.resize(size);
    return size == 0 ||
           stream.readExact(packet.body.data(), size, std::chrono::seconds(5));
  }

  // Under the lock, as all below.
  void say(Client &client, const std::string &bytes) {
    if (!_silent)
      client.stream.write(bytes, std::chrono::seconds(5));
  }
  void give(Client &client, PhMqttMessage message, int qos) {
    message.qos = std::min(message.qos, qos);
    say(client, phMqttPublish(message, ++client.lastId));
  }
  void route(PhMqttMessage message) {
    if (message.retain && message.payload.empty())
      _retained.erase(message.topic);
    else if (message.retain)
      _retained[message.topic] = message;
    message.retain = false; // to who subscribed already, it is news
    for (Client &client : _clients)
      if (client.accepted)
        for (const auto &[filter, qos] : client.filters)
          if (phMqttCovers(filter, message.topic))
            give(client, message, qos);
  }

  void serve(Client &client) {
    if (!certFile.empty() && !client.stream.startServerTls(
                                 certFile, keyFile, std::chrono::seconds(5)))
      return;
    PhMqttPacket packet;
    bool inOrder = false;
    while (!inOrder && read(client.stream, packet)) {
      std::lock_guard lock(_mutex);
      inOrder = packet.type == PhMqttPacketType::Disconnect;
      if (!inOrder && !take(client, packet))
        break;
    }
    std::lock_guard lock(_mutex);
    client.stream.shutdown();
    if (client.accepted && client.will && !inOrder) {
      _published.push_back(*client.will);
      route(*client.will);
    }
    client.accepted = false;
  }

  bool take(Client &client, const PhMqttPacket &packet) {
    const std::string &body = packet.body;
    switch (packet.type) {
    case PhMqttPacketType::Connect: {
      _lastConnect = body;
      ++_logins;
      const auto flags = static_cast<uint8_t>(body.at(7));
      size_t at = 10;
      text(body, at); // the client's id
      if (flags & 0x04) {
        PhMqttMessage will;
        will.topic = text(body, at);
        will.payload = text(body, at);
        will.qos = flags >> 3 & 3;
        will.retain = flags & 0x20;
        client.will = will;
      }
      const std::string who = flags & 0x80 ? text(body, at) : "";
      const std::string secret = flags & 0x40 ? text(body, at) : "";
      const bool allowed = who == user && secret == password;
      say(client, {0x20, 2, 0, static_cast<char>(allowed ? 0 : 5)});
      client.accepted = allowed;
      return allowed;
    }
    case PhMqttPacketType::Publish: {
      const auto published = phMqttReadPublish(packet);
      if (!published || published->message.payload.size() > largest)
        return false;
      _published.push_back(published->message);
      if (published->id && _acknowledges)
        say(client, phMqttPuback(published->id));
      route(published->message);
      return true;
    }
    case PhMqttPacketType::Subscribe: {
      if (const auto message = std::exchange(_beforeSubscribe, std::nullopt))
        route(*message);
      std::string answer = {static_cast<char>(0x90), 0, body.at(0), body.at(1)};
      std::vector<std::string> taken;
      for (size_t at = 2; at < body.size();) {
        const std::string filter = text(body, at);
        const int qos = body.at(at++);
        _subscribes.push_back(filter);
        const bool refused = refusedFilters.contains(filter);
        answer += static_cast<char>(refused ? 0x80 : qos);
        if (!refused) {
          client.filters[filter] = qos;
          taken.push_back(filter);
        }
      }
      answer[1] = static_cast<char>(answer.size() - 2);
      say(client, answer);
      for (const auto &filter : taken)
        for (const auto &[topic, message] : _retained)
          if (phMqttCovers(filter, topic))
            give(client, message, client.filters[filter]);
      return true;
    }
    case PhMqttPacketType::Unsubscribe: {
      for (size_t at = 2; at < body.size();)
        client.filters.erase(text(body, at));
      say(client, {static_cast<char>(0xB0), 2, body.at(0), body.at(1)});
      return true;
    }
    case PhMqttPacketType::Pingreq:
      ++_pings;
      say(client, {static_cast<char>(0xD0), 0});
      return true;
    default:
      return true;
    }
  }

  PhTcpListener _listener;
  mutable std::mutex _mutex;
  std::list<Client> _clients;
  bool _silent = false;
  bool _acknowledges = true;
  std::optional<PhMqttMessage> _beforeSubscribe;
  std::map<std::string, PhMqttMessage> _retained;
  std::vector<PhMqttMessage> _published;
  std::vector<std::string> _subscribes;
  std::string _lastConnect;
  int _logins = 0;
  int _pings = 0;
  std::jthread _thread;
};
