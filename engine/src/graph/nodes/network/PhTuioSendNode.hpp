#pragma once

#include "graph/PhGraphNode.hpp"
#include "math/PhVector.hpp"
#include "network/PhTuio.hpp"
#include "reflection/PhApi.hpp"

#include <memory>
#include <string>

// Sends what an Object Sensor has by TUIO 1.1, as a touch frame or a camera
// tracker would: fingers (2Dcur), markers (2Dobj, each by the number that is
// its label) or blobs (2Dblb, with their size). The surface is the rectangle
// from `areaMin`, its top-left corner, to `areaMax`; what is beside it is not
// there.
//
// Each frame is sent as it comes, and the last one again once a second, for a
// receiver that was started later or missed one. Stopped, it says that nothing
// is there.
class PH_API PhTuioSendNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhTuioSendNode();
  ~PhTuioSendNode() override;

  const std::string &host() const;
  void setHost(const std::string &host);
  int port() const;
  void setPort(int port);
  PhTuioProfile profile() const;
  void setProfile(PhTuioProfile profile);
  const std::string &source() const;
  void setSource(const std::string &source);
  PhVector2f areaMin() const;
  void setAreaMin(const PhVector2f &corner);
  PhVector2f areaMax() const;
  void setAreaMax(const PhVector2f &corner);

  void onStart() override;
  void onStop() override;
  void process() override;
};
