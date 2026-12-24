#pragma once

#include <core/PhRef.hpp>
#include <graph/PhGraphNode.hpp>

#include <memory>
#include <string>
#include <vector>

class PhMqttConnectionResource;
class PhMqttHomeDevice;
class PhVariablesResource;

// Shows the variables of Variables assets in Home Assistant while the graph
// plays, as the entities of one device; and sets them when they are set there.
// Out: "connected", "error".
class PhMqttHomeDeviceNode : public PhGraphNode {
public:
  PhMqttHomeDeviceNode();
  ~PhMqttHomeDeviceNode() override;

  PhRef<PhMqttConnectionResource> connection() const;
  void setConnection(PhRef<PhMqttConnectionResource> connection);
  std::vector<std::shared_ptr<PhVariablesResource>> variables() const;
  void
  setVariables(const std::vector<std::shared_ptr<PhVariablesResource>> &assets);
  bool writable() const { return _writable; }
  void setWritable(bool writable);
  const std::string &title() const { return _title; }
  void setTitle(const std::string &title);
  float interval() const { return _interval; }
  void setInterval(float seconds);
  const std::string &deviceId() const { return _deviceId; }
  void setDeviceId(const std::string &id);
  const std::string &discoveryPrefix() const { return _discoveryPrefix; }
  void setDiscoveryPrefix(const std::string &prefix);

  void process() override;
  bool needsGraphTick() const override { return _started; }

protected:
  void onStart() override;
  void onStop() override;

private:
  template <typename T>
  void change(T &setting, const T &value, const char *property);

  PhRef<PhMqttConnectionResource> _connection;
  std::vector<std::shared_ptr<PhVariablesResource>> _variables;
  bool _writable = true;
  std::string _title;
  float _interval = 1.0f;
  std::string _deviceId;
  std::string _discoveryPrefix = "homeassistant";
  bool _started = false;
  std::unique_ptr<PhMqttHomeDevice> _device; // made again for other settings
};
