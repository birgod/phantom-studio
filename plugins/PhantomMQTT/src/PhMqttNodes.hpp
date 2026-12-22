#pragma once

#include <core/PhRef.hpp>
#include <graph/PhGraphNode.hpp>

#include <cstdint>
#include <deque>
#include <memory>
#include <optional>
#include <string>

class PhMqttConnectionResource;
class PhMqttListener;
struct PhMqttMessage;

// Fires for each message that comes for a topic, one a step so none is lost
// ("waiting" says how many are behind it); with `latest` only the newest, for
// a value that changes faster than the graph steps.
// Out: "topic", "data" (JSON as a value, else the text), "text", "retained",
// "waiting", "error", "received" (exec). In a OneShot Graph Scene each message
// starts a run.
class PhMqttSubscribeNode : public PhGraphNode {
public:
  PhMqttSubscribeNode();
  ~PhMqttSubscribeNode() override;

  PhRef<PhMqttConnectionResource> connection() const;
  void setConnection(PhRef<PhMqttConnectionResource> connection);
  const std::string &topic() const { return _topic; }
  void setTopic(const std::string &topic);
  int qos() const { return _qos; }
  void setQos(int qos);
  bool latest() const { return _latest; }
  void setLatest(bool latest);

  void process() override;
  bool needsGraphTick() const override { return _listener != nullptr; }
  void startRun(const PhVariant &event) override;

protected:
  void onStart() override;
  void onStop() override;

private:
  void listen();
  void listenAgain();
  void give(const PhVariant &event);

  PhRef<PhMqttConnectionResource> _connection;
  std::string _topic;
  int _qos = 0;
  bool _latest = false;
  bool _listens = false; // between start and stop, unless a run's instance
  std::unique_ptr<PhMqttListener> _listener;
  std::deque<std::shared_ptr<const PhMqttMessage>> _arrived;
};

// Publishes "payload" when "publish" fires, and with `onChange` whenever it is
// another than was published last. A list or an object is written as JSON.
// The "topic" input, when it has a value, is used in place of the property.
// Out: "error", "done" and "failed" (exec): whether it was handed on to be
// sent.
class PhMqttPublishNode : public PhGraphNode {
public:
  PhMqttPublishNode();
  ~PhMqttPublishNode() override;

  PhRef<PhMqttConnectionResource> connection() const;
  void setConnection(PhRef<PhMqttConnectionResource> connection);
  const std::string &topic() const { return _topic; }
  void setTopic(const std::string &topic);
  int qos() const { return _qos; }
  void setQos(int qos);
  bool retain() const { return _retain; }
  void setRetain(bool retain);
  bool onChange() const { return _onChange; }
  void setOnChange(bool onChange);

  void process() override;

protected:
  void onStart() override;

private:
  PhRef<PhMqttConnectionResource> _connection;
  std::string _topic;
  int _qos = 0;
  bool _retain = false;
  bool _onChange = false;
  uint64_t _seenPublish = 0;
  struct Told {
    std::string topic;
    std::string payload;
    bool operator==(const Told &) const = default;
  };
  std::optional<Told> _told;
};
