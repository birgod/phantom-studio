#pragma once

#include <serialization/PhArchive.hpp>

#include <array>
#include <chrono>
#include <cstdint>
#include <map>
#include <memory>
#include <optional>
#include <string>
#include <utility>
#include <vector>

class PhMqttConnectionResource;
class PhMqttListener;
class PhVariablesResource;

// The variables of Variables assets as a device of Home Assistant, by its MQTT
// discovery (2024.11 and later). Everything it says is retained: Home
// Assistant finds the device again when it is the one that started later.
//
//   <prefix>/device/<device>/config       what there is
//   phantom/<device>/available            online while it is shown
//   phantom/<device>/<entity>             a value
//   phantom/<device>/<entity>/set         a value to be set

// A variable as an entity. Which kind it is says how its values are written.
struct PhMqttHomeEntity {
  std::string key; // its own among the device's, and in topics
  std::string name;
  std::string platform; // number, switch, text, light, sensor, binary_sensor
  std::shared_ptr<PhVariablesResource> variables;
  std::string variable;
  std::string type; // the variable's
  std::optional<std::pair<double, double>> range;

  // Whether Home Assistant may set it.
  bool isSet() const;
  // How it is described, as one of the device of this id.
  PhArchive config(const std::string &device) const;
  // What it is now; empty when it cannot be told. `lit` is kept at the colour
  // a light has while it is on, for it to come on again as it was.
  std::string state(std::array<double, 3> &lit) const;
  // Sets the variable to what a message says. Throws std::invalid_argument
  // when it cannot be that.
  void take(const std::string &payload, const std::array<double, 3> &lit) const;
};

// Those of the assets, in their order. What means nothing outside of a project
// (an asset, a node) and what is no single value is left out.
std::vector<PhMqttHomeEntity> phMqttHomeEntities(
    const std::vector<std::shared_ptr<PhVariablesResource>> &assets,
    bool writable);

// `text` as an id: letters, digits, _ and -.
std::string phMqttHomeId(const std::string &text);

class PhMqttHomeDevice {
public:
  struct Settings {
    std::string id;
    std::string title;
    std::string prefix = "homeassistant";
    bool writable = true;
    // How often a value that keeps changing is told.
    std::chrono::milliseconds interval{1000};
    std::vector<std::shared_ptr<PhVariablesResource>> variables;
  };

  PhMqttHomeDevice(std::shared_ptr<PhMqttConnectionResource> connection,
                   Settings settings);
  // Says that it is gone. The device stays, as one that is unavailable.
  ~PhMqttHomeDevice();
  PhMqttHomeDevice(const PhMqttHomeDevice &) = delete;
  PhMqttHomeDevice &operator=(const PhMqttHomeDevice &) = delete;

  // Sets what was asked for, and tells what is new. Never waits.
  void step();
  // Why nothing is shown; empty when there is no such reason.
  std::string error() const;
  size_t count() const { return _entities.size(); }

private:
  using Clock = std::chrono::steady_clock;
  struct Told {
    PhMqttHomeEntity entity;
    std::string state; // as told last; empty for not yet
    uint64_t changes = 0;
    bool isMoving = false;
    Clock::time_point nextAt;
    std::array<double, 3> lit{1.0, 1.0, 1.0};
  };

  void look();
  void take();
  bool describe();
  void tellValues();
  bool send(const std::string &topic, const std::string &payload);
  PhArchive config() const;

  const std::shared_ptr<PhMqttConnectionResource> _connection;
  const Settings _settings;
  const std::string _base;
  const std::string _configTopic;
  std::unique_ptr<PhMqttListener> _commands;
  std::unique_ptr<PhMqttListener> _before; // the description that is retained

  std::vector<Told> _entities;
  Clock::time_point _nextLook;
  uint64_t _connected = 0; // the connection that was told what is below
  std::string _described;
  bool _isOnline = false;
  // The kinds of the entities Home Assistant knows of, by their keys.
  std::map<std::string, std::string> _known;
};
