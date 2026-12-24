#pragma once

#include <network/PhMdns.hpp>
#include <serialization/PhArchive.hpp>

#include <map>
#include <memory>
#include <string>
#include <string_view>
#include <vector>

// What Home Assistant says over its WebSocket API, and what it is told: the
// messages, without the connection.
// https://contributors.home-assistant.io/core/internals/websocket-api/

// An entity ("switch.fan", "sensor.hall_temperature") as it is at one time.
struct PhHomeAssistantState {
  std::string entity;
  std::string state; // "on", "21.5", "unavailable"
  PhArchive attributes = PhArchive::object();

  // Whether the device can be reached; what it is may be unknown all the same.
  bool isAvailable() const { return state != "unavailable"; }
  // What a person calls it; its id when it has no name.
  std::string name() const;
  // The state, or the attribute when one is named, as what it means: a number,
  // a truth value (of what is only ever on or off), else its text. Null while
  // it is not known.
  PhArchive value(const std::string &attribute = {}) const;
};
using PhHomeAssistantStates =
    std::map<std::string, std::shared_ptr<const PhHomeAssistantState>>;

// Brings `states` up to date with an event of "subscribe_entities", which has
// whole entities ("a"), the ones gone ("r"), and what changed of one ("c").
// The ids of those it was about.
std::vector<std::string> phHomeAssistantApply(const PhArchive &event,
                                              PhHomeAssistantStates &states);

// Something it can be asked to do: "switch.turn_on".
struct PhHomeAssistantAction {
  std::string name;
  bool responds = false; // with more than that it was done
};
// By id, from the answer to "get_services".
std::map<std::string, PhHomeAssistantAction>
phHomeAssistantActions(const PhArchive &services);

// Something that happened: a remote's button, a tag held to a reader.
struct PhHomeAssistantEvent {
  // What it is listened to by: the type of an event of Home Assistant
  // ("tag_scanned"), or an entity that stands for one ("event.doorbell").
  std::string event;
  std::string type; // the entity's: "double_press"
  PhArchive data = PhArchive::object();
};
// Whether `event` names an entity, not a type.
bool phHomeAssistantIsEventEntity(const std::string &event);
// Whether `data` has all that is in `wanted`, whatever else it has.
bool phHomeAssistantMatches(const PhArchive &data, const PhArchive &wanted);

struct PhHomeAssistantCall {
  std::string action;
  std::vector<std::string> entities;
  PhArchive data = PhArchive::object();
};
// The message, but for its id. Why there is none, in `why`, when the action is
// not the name of one.
PhArchive phHomeAssistantCallMessage(const PhHomeAssistantCall &call,
                                     bool responds, std::string &why);
// Whether it is about a lock or an alarm.
bool phHomeAssistantIsSecurity(const PhHomeAssistantCall &call);

// "switch.fan, switch.lamp" as ids, each once.
std::vector<std::string> phHomeAssistantEntities(std::string_view text);
// "switch" of "switch.fan"; empty for what is no id.
std::string phHomeAssistantDomain(const std::string &id);

// The address a person gives, as a browser has it, taken apart.
struct PhHomeAssistantAddress {
  std::string origin; // "http://192.168.1.10:8123"
  std::string socket; // "ws://192.168.1.10:8123/api/websocket"
  bool isEncrypted = false;
};
// Empty strings for what is no address.
PhHomeAssistantAddress phHomeAssistantAddress(std::string_view url);
// Where one that was found on the network says it is; empty for what is none.
std::string phHomeAssistantUrl(const PhMdnsFound &found);
