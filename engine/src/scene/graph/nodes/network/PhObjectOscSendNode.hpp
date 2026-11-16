#pragma once

#include "math/PhVector.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

// Sends what an Object Sensor has by OSC: one message for each object, together
// in one bundle, for each frame. `arguments` says what is in a message as words
// (a number or a word goes as it is, and these are the object's own):
//   {id} {x} {z} {vx} {vz} {width} {depth} {motion} {seen} {age}
// With `normalized`, positions, speeds and sizes are parts of the area from
// `areaMin` to `areaMax`, 0 to 1, which is what a content made for no
// particular room wants.
class PH_API PhObjectOscSendNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhObjectOscSendNode();
  ~PhObjectOscSendNode() override;

  const std::string &getHost() const;
  void setHost(const std::string &host);
  int getPort() const;
  void setPort(int port);
  const std::string &getAddress() const;
  void setAddress(const std::string &address);
  const std::string &getArguments() const;
  void setArguments(const std::string &arguments);
  bool getNormalized() const;
  void setNormalized(bool normalized);
  PhVector2f getAreaMin() const;
  void setAreaMin(const PhVector2f &corner);
  PhVector2f getAreaMax() const;
  void setAreaMax(const PhVector2f &corner);

  void onStart() override;
  void onStop() override;
  void process() override;
};
