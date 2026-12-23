#pragma once

#include <resource/device/PhDeviceResource.hpp>
#include "PhPjLink.hpp"

#include <chrono>
#include <memory>
#include <string>

// A projector (or a display) that speaks PJLink, as a device.
//
// It is asked how it is every so often, over a connection of its own each time:
// many take one at a time, and another controller is to have its turn. What it
// is told goes out at once.
//
// The newest command of a kind counts, and it is kept until the projector takes
// it: an input cannot be chosen while it warms up, nor anything while it is not
// there. Once taken it is not repeated, so that the remote control still works.
//
// Letting go of the asset leaves the projector as it is.
class PhPjLinkResource : public PhDeviceResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhPjLinkResource();
  ~PhPjLinkResource() override;

  std::string host() const;
  void setHost(const std::string &host);
  int port() const;
  void setPort(int port);
  // The name of its password among this machine's secrets.
  std::string credential() const;
  void setCredential(const std::string &credential);
  double pollInterval() const; // seconds
  void setPollInterval(double seconds);

  // Commands, from any thread. False while the asset is not in use, when there
  // is nobody to send them.
  bool setPower(bool on);
  // By name ("HDMI 1", "Digital 1") or by code ("31").
  bool selectInput(const std::string &input);
  bool muteVideo(bool mute);
  bool muteAudio(bool mute);
  bool freeze(bool freeze);
  // One step up or down, now or not at all: there is no asking where it is.
  bool stepVolume(bool louder);
  bool stepMicrophone(bool louder);
  // Asks it now, also after a password was refused.
  void test();

  PhPjLinkState state() const;
  PhPjLinkPower power() const { return state().power; }
  std::string input() const; // what it is called
  // The inputs there are, one per line.
  std::string inputOptions() const;
  std::string projectorName() const;
  int lampHours() const; // of the lamp longest in use

  // Testing: a password without a secret, and less patience.
  void setTestPassword(const std::string &password);
  void setTestPace(std::chrono::milliseconds poll);

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
  void onEnable() override;
  void onDisable() override;
};
