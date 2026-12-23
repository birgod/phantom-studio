#pragma once

#include "reflection/PhApi.hpp"
#include "resource/device/PhDeviceResource.hpp"

#include <memory>
#include <string>
#include <vector>

class PhVariablesResource;

// The variables of Variables assets for other programs to find, read and set
// (OSCQuery): a show controller, a tablet's faders, a visual program. They are
// at "/Show/brightness", by the names of the asset and of the variable, with
// their types, ranges and descriptions; what a name has that OSC addresses do
// not take is "_" there. OSC messages set them, by UDP on the same port or on
// the WebSocket, which also tells who listens to one what it changes to.
//
// The protocol knows no password. Listening on 127.0.0.1 it is for programs on
// this machine; on 0.0.0.0 anybody on the network can read the variables and,
// while `writable`, set them, and finds them by itself (`advertise`). It is
// served while something uses it: a graph with an OSC Query node that plays.
class PH_API PhOscQueryResource : public PhDeviceResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhOscQueryResource();
  ~PhOscQueryResource() override;

  std::vector<std::shared_ptr<PhVariablesResource>> variables() const;
  void
  setVariables(const std::vector<std::shared_ptr<PhVariablesResource>> &assets);
  bool writable() const;
  void setWritable(bool writable);
  // What others find it as; the asset's name when empty.
  std::string title() const;
  void setTitle(const std::string &title);
  std::string address() const;
  void setAddress(const std::string &address);
  int port() const;
  void setPort(int port);
  bool advertise() const;
  void setAdvertise(bool advertise);

  // Where a program on this machine finds it.
  std::string url() const;
  // How many programs are connected to hear of changes.
  int clients() const;

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
  std::chrono::milliseconds retryInterval() const override;
};