#pragma once

#include "core/PhString.hpp"
#include "reflection/PhVariant.hpp"
#include "serialization/PhArchive.hpp"

#include <algorithm>
#include <chrono>
#include <condition_variable>
#include <cstdint>
#include <deque>
#include <memory>
#include <mutex>
#include <optional>
#include <stdexcept>
#include <string>
#include <utility>
#include <vector>

// What an Agent node shares with the nodes wired to its `agent` output
// (Observation, Action, Agent Tool). The agent's turn runs off the graph
// thread -- on its worker, or on the MCP server's HTTP thread for a CLI agent
// -- so it never touches those nodes: each owns one of these, locked, and the
// agent holds it for the turn. A node deleted mid-turn leaves the turn talking
// to state nobody reads any more, rather than to freed memory.

// The port type of the wire between an agent and what it is given.
inline constexpr const char *kPhAgentLinkType = "agent";
// The wire from an Agent Tool to the Tool Result that answers it.
inline constexpr const char *kPhAgentCallType = "agentCall";

// What an Action puts on its output.
enum class PhAgentValueType { Number, Integer, Bool, Text, Json, Pulse };

// The name an agent calls a node by: its own, with what a tool or parameter
// name cannot hold made an underscore.
inline std::string phAgentKey(const std::string &name) {
  std::string key;
  for (const char c : name)
    key.push_back(PhString::isAsciiAlnum(c) || c == '_' || c == '-' ? c : '_');
  return key.empty() ? std::string("unnamed") : key;
}

// The JSON Schema of a value of that type, for the tool that sets it.
inline PhArchive phAgentValueSchema(PhAgentValueType type) {
  switch (type) {
  case PhAgentValueType::Number:
    return PhArchive::object({{"type", "number"}});
  case PhAgentValueType::Integer:
    return PhArchive::object({{"type", "integer"}});
  case PhAgentValueType::Bool:
    return PhArchive::object({{"type", "boolean"}});
  case PhAgentValueType::Text:
    return PhArchive::object({{"type", "string"}});
  case PhAgentValueType::Json:
    return PhArchive::object();
  case PhAgentValueType::Pulse:
    return PhArchive::object(
        {{"type", "boolean"}, {"description", "true fires it"}});
  }
  return PhArchive::object();
}

// When an observation is put in front of the agent.
enum class PhAgentObservationShown {
  EveryRun,  // in every run's message
  OnRequest, // named there; read with read_observations when it wants it
};

// A sensor reading, a camera frame, a string: what the agent is shown.
struct PhAgentObservationState {
  std::mutex mutex;
  std::string key;
  std::string description;
  PhVariant value;
  PhAgentObservationShown shown = PhAgentObservationShown::EveryRun;
  int maxImageSize = 0; // longest side of a picture; 0 = what a model takes
  double changedAt = 0; // steady seconds the value last changed
};

// An output the agent drives. The agent writes `pending`; the Action node
// takes it on its next step and puts it on its port.
struct PhAgentActionState {
  std::mutex mutex;
  std::string key;
  std::string description;
  PhAgentValueType type = PhAgentValueType::Number;
  std::optional<PhArchive> pending;
  bool resetPending = false; // back to the default (the agent failed)
  PhArchive current;         // what is on the port, as JSON
};

// A tool made of graph: an Agent Tool node fires `called`, the graph runs, a
// Tool Result answers. The agent's thread waits for the answer; the graph
// thread never waits for anything.
struct PhAgentToolState {
  struct Call {
    uint64_t id = 0;
    PhArchive arguments;
  };

  std::mutex mutex;
  std::condition_variable answered;
  std::string key;
  std::string description;
  std::vector<std::pair<std::string, std::string>> parameters; // name, about
  double timeout = 30;
  std::deque<Call> waiting;       // not yet fired
  std::vector<uint64_t> inFlight; // fired, not yet answered
  // What has come back, by call id. An empty optional is a call that was
  // given up on (the graph stopped).
  std::vector<std::pair<uint64_t, std::optional<PhArchive>>> answers;
  uint64_t nextId = 1;
  bool stopped = false;

  // On the agent's thread: fire the tool and wait for its answer. Throws when
  // none comes in time, or the graph stops.
  PhArchive call(const PhArchive &arguments) {
    std::unique_lock lock(mutex);
    if (stopped)
      throw std::runtime_error("the graph is not running");
    const uint64_t id = nextId++;
    waiting.push_back({id, arguments});
    const auto deadline =
        std::chrono::steady_clock::now() +
        std::chrono::duration_cast<std::chrono::steady_clock::duration>(
            std::chrono::duration<double>(timeout > 0 ? timeout : 30));
    for (;;) {
      for (auto it = answers.begin(); it != answers.end(); ++it)
        if (it->first == id) {
          std::optional<PhArchive> result = std::move(it->second);
          answers.erase(it);
          if (!result)
            throw std::runtime_error("the graph stopped");
          return *result;
        }
      if (answered.wait_until(lock, deadline) == std::cv_status::timeout) {
        std::erase_if(waiting, [id](const Call &c) { return c.id == id; });
        std::erase(inFlight, id); // an answer arriving now finds no one
        throw std::runtime_error(key + " did not answer in time");
      }
    }
  }
  // On the graph thread.
  std::optional<Call> takeWaiting() {
    std::lock_guard lock(mutex);
    if (waiting.empty())
      return std::nullopt;
    Call call = std::move(waiting.front());
    waiting.pop_front();
    inFlight.push_back(call.id);
    return call;
  }
  // False when nobody is waiting for that call any more.
  bool answer(uint64_t id, std::optional<PhArchive> result) {
    {
      std::lock_guard lock(mutex);
      if (std::erase(inFlight, id) == 0)
        return false;
      answers.emplace_back(id, std::move(result));
    }
    answered.notify_all();
    return true;
  }
  // Whether that call is still waiting for its answer.
  bool isWaitingFor(uint64_t id) {
    std::lock_guard lock(mutex);
    return std::find(inFlight.begin(), inFlight.end(), id) != inFlight.end();
  }
  // Gives every waiting call up; later calls fail at once until restarted.
  void stop() {
    {
      std::lock_guard lock(mutex);
      stopped = true;
      for (const auto &call : waiting)
        answers.emplace_back(call.id, std::nullopt);
      for (const uint64_t id : inFlight)
        answers.emplace_back(id, std::nullopt);
      waiting.clear();
      inFlight.clear();
    }
    answered.notify_all();
  }
  void restart() {
    std::lock_guard lock(mutex);
    stopped = false;
    answers.clear();
  }
};
