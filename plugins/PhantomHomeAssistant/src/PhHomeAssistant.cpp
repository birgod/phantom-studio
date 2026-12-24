#include "PhHomeAssistant.hpp"

#include <core/PhString.hpp>
#include <reflection/PhNumberText.hpp>

#include <algorithm>
#include <array>
#include <cmath>

namespace {

template <size_t N>
bool isOneOf(const std::string &text,
             const std::array<std::string_view, N> &those) {
  return std::ranges::find(those, text) != those.end();
}

// Entities that are never anything but on or off. A media player is "on" too,
// but also "playing".
constexpr std::array<std::string_view, 12> kSwitches = {
    "automation", "binary_sensor", "calendar", "fan",
    "humidifier", "input_boolean", "light",    "remote",
    "schedule",   "script",        "siren",    "switch"};
constexpr std::array<std::string_view, 3> kNumbers = {"counter", "input_number",
                                                      "number"};

void change(PhHomeAssistantState &state, const PhArchive &diff) {
  if (const PhArchive &set = diff["+"]; set.isObject()) {
    state.state = set.value("s", state.state);
    if (const PhArchive &attributes = set["a"]; attributes.isObject())
      for (const auto &[name, value] : attributes.members())
        state.attributes[name] = value;
  }
  if (const PhArchive &gone = diff["-"]["a"]; gone.isArray())
    for (const PhArchive &name : gone.elements())
      state.attributes.remove(name.asString());
}

} // namespace

std::string PhHomeAssistantState::name() const {
  return attributes.value("friendly_name", entity);
}

PhArchive PhHomeAssistantState::value(const std::string &attribute) const {
  if (!isAvailable())
    return {};
  if (!attribute.empty()) {
    const PhArchive *found = attributes.find(attribute);
    return found ? *found : PhArchive();
  }
  if (state == "unknown")
    return {};
  const std::string domain = phHomeAssistantDomain(entity);
  if (isOneOf(domain, kSwitches) && (state == "on" || state == "off"))
    return PhArchive(state == "on");
  // A number only where Home Assistant says so: "0042" may be a code.
  if (isOneOf(domain, kNumbers) || attributes.has("unit_of_measurement") ||
      attributes.has("state_class")) {
    double number = 0.0;
    if (PhNumberText::parseReal(state, number) && std::isfinite(number))
      return PhArchive(number);
  }
  return PhArchive(state);
}

std::vector<std::string> phHomeAssistantApply(const PhArchive &event,
                                              PhHomeAssistantStates &states) {
  std::vector<std::string> about;
  if (const PhArchive &added = event["a"]; added.isObject())
    for (const auto &[id, whole] : added.members()) {
      auto state = std::make_shared<PhHomeAssistantState>();
      state->entity = id;
      state->state = whole.value("s", "unknown");
      if (whole["a"].isObject())
        state->attributes = whole["a"];
      states[id] = std::move(state);
      about.push_back(id);
    }
  if (const PhArchive &removed = event["r"]; removed.isArray())
    for (const PhArchive &id : removed.elements())
      if (states.erase(id.asString()))
        about.push_back(id.asString());
  if (const PhArchive &changed = event["c"]; changed.isObject())
    for (const auto &[id, diff] : changed.members())
      if (const auto it = states.find(id); it != states.end()) {
        // Somebody may be reading the one there is.
        auto state = std::make_shared<PhHomeAssistantState>(*it->second);
        change(*state, diff);
        it->second = std::move(state);
        about.push_back(id);
      }
  return about;
}

std::map<std::string, PhHomeAssistantAction>
phHomeAssistantActions(const PhArchive &services) {
  std::map<std::string, PhHomeAssistantAction> actions;
  if (!services.isObject())
    return actions;
  for (const auto &[domain, all] : services.members())
    if (all.isObject())
      for (const auto &[service, about] : all.members())
        actions[domain + "." + service] = {about.value("name", ""),
                                           about["response"].isObject()};
  return actions;
}

bool phHomeAssistantIsEventEntity(const std::string &event) {
  return phHomeAssistantDomain(event) == "event";
}

bool phHomeAssistantMatches(const PhArchive &data, const PhArchive &wanted) {
  if (wanted.isObject())
    return data.isObject() &&
           std::ranges::all_of(wanted.members(), [&](const auto &member) {
             const PhArchive *found = data.find(member.first);
             return found && phHomeAssistantMatches(*found, member.second);
           });
  if (wanted.isNumber() && data.isNumber())
    return wanted.asDouble() == data.asDouble();
  return wanted == data;
}

PhArchive phHomeAssistantCallMessage(const PhHomeAssistantCall &call,
                                     bool responds, std::string &why) {
  const std::string action = PhString::toLower(PhString::trim(call.action));
  const std::string domain = phHomeAssistantDomain(action);
  if (domain.empty()) {
    why = action.empty()
              ? "Give the action: switch.turn_on."
              : "'" + action + "' is no action: they are like switch.turn_on.";
    return {};
  }
  PhArchive message =
      PhArchive::object({{"type", "call_service"},
                         {"domain", domain},
                         {"service", action.substr(domain.size() + 1)}});
  if (!call.data.empty())
    message["service_data"] = call.data;
  if (!call.entities.empty())
    message["target"] =
        PhArchive::object({{"entity_id", PhArchive::arrayOf(call.entities)}});
  // Asked for where there is none, it is an error.
  if (responds)
    message["return_response"] = true;
  return message;
}

bool phHomeAssistantIsSecurity(const PhHomeAssistantCall &call) {
  const auto isSecurity = [](std::string_view id) {
    const std::string domain =
        phHomeAssistantDomain(PhString::toLower(PhString::trim(id)));
    return domain == "lock" || domain == "alarm_control_panel";
  };
  if (isSecurity(call.action) || std::ranges::any_of(call.entities, isSecurity))
    return true;
  // They may be among the data as well: one, several in a text, or a list.
  const PhArchive &named = call.data["entity_id"];
  std::vector<std::string> ids;
  if (named.isString())
    ids = phHomeAssistantEntities(named.asString());
  else if (named.isArray())
    for (const PhArchive &id : named.elements())
      ids.push_back(id.asString());
  return std::ranges::any_of(ids, isSecurity);
}

std::vector<std::string> phHomeAssistantEntities(std::string_view text) {
  std::vector<std::string> ids;
  std::string id;
  const auto flush = [&] {
    if (!id.empty() && std::ranges::find(ids, id) == ids.end())
      ids.push_back(id);
    id.clear();
  };
  for (const char c : PhString::toLower(text))
    if (c == ',' || PhString::isAsciiSpace(c))
      flush();
    else
      id += c;
  flush();
  return ids;
}

std::string phHomeAssistantDomain(const std::string &id) {
  const size_t dot = id.find('.');
  if (dot == std::string::npos || dot == 0 || dot + 1 == id.size() ||
      id.find('.', dot + 1) != std::string::npos)
    return {};
  return id.substr(0, dot);
}

PhHomeAssistantAddress phHomeAssistantAddress(std::string_view url) {
  std::string text(PhString::trim(url));
  bool isEncrypted = false;
  bool hasScheme = true;
  const std::string start = PhString::toLower(text.substr(0, 8));
  if (start.starts_with("https://")) {
    isEncrypted = true;
    text.erase(0, 8);
  } else if (start.starts_with("http://")) {
    text.erase(0, 7);
  } else if (text.find("://") != std::string::npos) {
    return {};
  } else {
    hasScheme = false;
  }
  // As copied from a browser it has the page's path behind it.
  text.resize(std::min(text.find_first_of("/?#"), text.size()));
  if (text.empty() || text.find('@') != std::string::npos ||
      std::ranges::any_of(text, PhString::isAsciiSpace))
    return {};
  // "192.168.1.10" alone means where Home Assistant usually is.
  const size_t bracket = text.rfind(']');
  if (!hasScheme &&
      text.find(':', bracket == std::string::npos ? 0 : bracket) ==
          std::string::npos)
    text += ":8123";
  return {(isEncrypted ? "https://" : "http://") + text,
          (isEncrypted ? "wss://" : "ws://") + text + "/api/websocket",
          isEncrypted};
}

std::string phHomeAssistantUrl(const PhMdnsFound &found) {
  // Its address at home is empty when it does not know; the last is what older
  // ones say, and may be the one from outside.
  for (const char *key : {"internal_url", "base_url"})
    if (const auto address = phHomeAssistantAddress(found.value(key));
        !address.origin.empty())
      return address.origin;
  if (!found.address.isValid() || found.port == 0)
    return {};
  return "http://" + found.address.toString() + ":" +
         std::to_string(found.port);
}
