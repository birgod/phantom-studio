#pragma once

#include <network/PhEndpoint.hpp>
#include <network/PhIpAddress.hpp>
#include <network/PhTcpListener.hpp>
#include <network/PhTcpSocket.hpp>
#include <network/PhWebSocket.hpp>
#include <serialization/PhArchive.hpp>

#include <chrono>
#include <functional>
#include <list>
#include <map>
#include <mutex>
#include <string>
#include <thread>
#include <vector>

// A Home Assistant for tests, on the loopback, that keeps to the rules of the
// real one: a token first, ids that rise. It does nothing with an action but to
// remember it.
class PhFakeHomeAssistant {
public:
  std::string token = "good";
  bool knowsEntities = true; // false: one older than subscribe_entities
  bool isAdmin = true;       // whoever has the token

  PhFakeHomeAssistant() {
    _listener.listen(PhEndpoint(PhIpAddress::loopback(), 0));
    _listener.setBlocking(false);
  }
  ~PhFakeHomeAssistant() { stop(); }

  std::string url() const {
    return "http://127.0.0.1:" +
           std::to_string(_listener.localEndpoint().port());
  }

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
        client.thread =
            std::jthread([this, &client, raw = std::move(socket)]() mutable {
              if (client.socket.accept(std::move(raw)))
                serve(client);
            });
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
  // Ends every connection, as a restart does.
  void dropClients() {
    std::lock_guard lock(_mutex);
    for (Client &client : _clients) {
      client.entities = 0;
      client.events.clear();
      client.socket.shutdown();
    }
  }

  // An entity is this from now on.
  void set(const std::string &id, const std::string &state,
           PhArchive attributes = PhArchive::object()) {
    std::lock_guard lock(_mutex);
    PhArchive whole =
        PhArchive::object({{"s", state}, {"a", std::move(attributes)}});
    const bool isNew = !_states.contains(id);
    _states[id] = whole;
    PhArchive change = whole;
    if (!isNew)
      change = PhArchive::object({{"+", whole}});
    PhArchive about = PhArchive::object();
    about[id] = change;
    tell(PhArchive::object({{isNew ? "a" : "c", about}}));
  }
  void remove(const std::string &id) {
    std::lock_guard lock(_mutex);
    _states.erase(id);
    tell(PhArchive::object({{"r", PhArchive::array({id})}}));
  }
  // Tells whoever asked for events of this type.
  void fire(const std::string &type, PhArchive data) {
    std::lock_guard lock(_mutex);
    for (Client &client : _clients)
      for (const auto &[id, wanted] : client.events)
        if (wanted == type)
          say(client,
              PhArchive::object(
                  {{"id", id},
                   {"type", "event"},
                   {"event", PhArchive::object({{"event_type", type},
                                                {"data", data},
                                                {"origin", "LOCAL"}})}}));
  }
  // How often events of this type are asked for now.
  int listeners(const std::string &type) const {
    std::lock_guard lock(_mutex);
    int count = 0;
    for (const Client &client : _clients)
      for (const auto &[id, wanted] : client.events)
        count += wanted == type;
    return count;
  }
  // It takes what comes, and says nothing any more.
  void setSilent(bool silent) {
    std::lock_guard lock(_mutex);
    _silent = silent;
  }
  // Actions are taken, but not answered.
  void setAnswers(bool answers) {
    std::lock_guard lock(_mutex);
    _answers = answers;
  }

  // The actions it was asked for, without their ids.
  std::vector<PhArchive> calls() const {
    std::lock_guard lock(_mutex);
    return _calls;
  }
  int logins() const { return count(_logins); }
  int pings() const { return count(_pings); }
  int reusedIds() const { return count(_reusedIds); }

private:
  struct Client {
    PhWebSocket socket;
    int lastId = 0;
    int entities = 0;                  // the id of its subscription
    std::map<int, std::string> events; // by the same, the type
    std::jthread thread;               // last: it uses the others
  };

  int count(const int &of) const {
    std::lock_guard lock(_mutex);
    return of;
  }

  // Under the lock, as all below.
  void say(Client &client, const PhArchive &message) {
    if (!_silent)
      client.socket.sendText(message.toJson());
  }
  void tell(const PhArchive &event) {
    for (Client &client : _clients)
      if (client.entities)
        say(client, PhArchive::object({{"id", client.entities},
                                       {"type", "event"},
                                       {"event", event}}));
  }
  void answer(Client &client, int id, PhArchive result) {
    say(client, PhArchive::object({{"id", id},
                                   {"type", "result"},
                                   {"success", true},
                                   {"result", std::move(result)}}));
  }
  void fail(Client &client, int id, const char *code, const char *why) {
    say(client, PhArchive::object(
                    {{"id", id},
                     {"type", "result"},
                     {"success", false},
                     {"error",
                      PhArchive::object({{"code", code}, {"message", why}})}}));
  }

  void serve(Client &client) {
    PhWebSocket::Message message;
    {
      std::lock_guard lock(_mutex);
      say(client, PhArchive::object({{"type", "auth_required"},
                                     {"ha_version", "2026.12.3"}}));
    }
    if (!client.socket.receive(message))
      return;
    {
      std::lock_guard lock(_mutex);
      ++_logins;
      const bool isRight =
          PhArchive::fromJson(message.data).value("access_token", "") == token;
      say(client,
          PhArchive::object({{"type", isRight ? "auth_ok" : "auth_invalid"},
                             {"ha_version", "2026.12.3"}}));
      if (!isRight) {
        client.socket.close();
        return;
      }
    }
    while (client.socket.receive(message)) {
      std::lock_guard lock(_mutex);
      take(client, PhArchive::fromJson(message.data));
    }
  }

  void take(Client &client, const PhArchive &message) {
    const int id = message.value("id", 0);
    const std::string type = message.value("type", "");
    if (id <= client.lastId) {
      ++_reusedIds;
      return fail(client, id, "id_reuse",
                  "Identifier values have to increase.");
    }
    client.lastId = id;
    if (type == "ping") {
      ++_pings;
      say(client, PhArchive::object({{"id", id}, {"type", "pong"}}));
    } else if (type == "subscribe_entities") {
      if (!knowsEntities)
        return fail(client, id, "unknown_command", "Unknown command.");
      answer(client, id, {});
      client.entities = id;
      PhArchive all = PhArchive::object();
      for (const auto &[entity, whole] : _states)
        all[entity] = whole;
      say(client,
          PhArchive::object({{"id", id},
                             {"type", "event"},
                             {"event", PhArchive::object({{"a", all}})}}));
    } else if (type == "subscribe_events") {
      const std::string event = message.value("event_type", "");
      if (!isAdmin && !event.starts_with("service_"))
        return fail(client, id, "unauthorized", "Unauthorized");
      client.events[id] = event;
      answer(client, id, {});
    } else if (type == "unsubscribe_events") {
      if (client.events.erase(message.value("subscription", 0)) == 0)
        return fail(client, id, "not_found", "Subscription not found.");
      answer(client, id, {});
    } else if (type == "get_services") {
      answer(client, id, PhArchive::fromJson(R"({
        "switch": {"turn_on": {"name": "Turn on"}, "toggle": {}},
        "lock": {"unlock": {"name": "Unlock"}},
        "weather": {"get_forecasts": {"name": "Get forecasts",
                                      "response": {"optional": false}}}})"));
    } else if (type == "call_service") {
      PhArchive call = message;
      call.remove("id");
      _calls.push_back(call);
      if (!_answers)
        return;
      if (message.value("service", "") == "broken")
        return fail(client, id, "home_assistant_error", "The device is broken");
      PhArchive result = PhArchive::object({{"context", PhArchive::object()}});
      if (message.value("return_response", false))
        result["response"] = PhArchive::object({{"sunny", true}});
      answer(client, id, std::move(result));
    } else {
      answer(client, id, {});
    }
  }

  PhTcpListener _listener;
  mutable std::mutex _mutex;
  std::list<Client> _clients;
  std::map<std::string, PhArchive> _states;
  std::vector<PhArchive> _calls;
  bool _silent = false;
  bool _answers = true;
  int _logins = 0;
  int _pings = 0;
  int _reusedIds = 0;
  std::jthread _thread;
};
