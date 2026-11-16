#pragma once

#include <scene/graph/PhGraphNode.hpp>

#include <memory>
#include <string>
#include <vector>

// Graph nodes that read and write any ROS topic, in any message type an
// installed package defines -- what the ROS Device's sensors do not cover:
// commands (geometry_msgs/Twist to a robot), states (sensor_msgs/JointState),
// a std_msgs/String, a package's own messages.
//
// A message travels the graph as JSON text ("message"), fields in the
// definition's order. The fields a graph cares about can also have pins of
// their own: list their paths in "fields" ("linear.x", "header.frame_id",
// "position[2]") and each becomes a pin carrying a number, a flag or text.
//
// Both reach ROS through the plugin's runtime, which they start when they
// first need it; while it cannot run (or the topic cannot be used yet) they
// keep trying, and "status" says why.

// Source node: the newest message on `topic`. Fires "received" on a step
// that brought one; the pins keep the last message otherwise.
class PhRosSubscribeNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRosSubscribeNode();
  ~PhRosSubscribeNode() override;

  const std::string &topic() const;
  void setTopic(const std::string &topic);
  // "geometry_msgs/msg/Twist"; empty takes the type the graph carries the
  // topic in, once something publishes it.
  const std::string &type() const;
  void setType(const std::string &type);
  // Paths of the fields that get pins of their own.
  const std::vector<std::string> &fields() const;
  void setFields(const std::vector<std::string> &fields);

  // Topics the graph carries, "topic\ttopic  (type)" per line
  // (options_method).
  std::string getTopicListStr() const;
  // The topic's types first, then every installed one (options_method).
  std::string getTypeListStr() const;
  std::string getStatus() const;

  void process() override;

protected:
  void onLoad() override;
  void onUnload() override;
};

// Action node: publishes on `topic` when triggered. The message is "message"
// (JSON; empty is a message at its defaults) with each field pin's value put
// in on top, so a Twist can be one wire into "linear.x". Fires "done", or
// "failed" with the reason in "error".
class PhRosPublishNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhRosPublishNode();
  ~PhRosPublishNode() override;

  const std::string &topic() const;
  void setTopic(const std::string &topic);
  // Empty takes the type the graph carries the topic in.
  const std::string &type() const;
  void setType(const std::string &type);
  // "default" (reliable), "sensor" (best effort) or "latched" (kept for
  // late subscribers).
  const std::string &qos() const;
  void setQos(const std::string &qos);
  const std::vector<std::string> &fields() const;
  void setFields(const std::vector<std::string> &fields);

  std::string getTopicListStr() const;
  std::string getTypeListStr() const;
  std::string getQosListStr() const;
  // A message of the type at its defaults, as JSON: the fields there are.
  std::string getMessageTemplate() const;
  std::string getStatus() const;

  void process() override;

protected:
  void onUnload() override;
};
