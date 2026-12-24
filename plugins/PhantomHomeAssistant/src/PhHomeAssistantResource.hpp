#pragma once

#include <core/PhInboxes.hpp>
#include <resource/device/PhDeviceResource.hpp>
#include "PhHomeAssistant.hpp"

#include <chrono>
#include <memory>
#include <stop_token>
#include <string>
#include <vector>

// An entity as it is from now on; without a state it is gone.
struct PhHomeAssistantNews {
  std::string entity;
  std::shared_ptr<const PhHomeAssistantState> state;
};
// What one listener wants to hear of.
struct PhHomeAssistantTopic {
  std::string entity;
  uint64_t listener = 0;
};
using PhHomeAssistantInboxes =
    PhInboxes<PhHomeAssistantNews, PhHomeAssistantTopic>;
class PhHomeAssistantListener;
using PhHomeAssistantEventInboxes =
    PhInboxes<PhHomeAssistantEvent, std::string>;
class PhHomeAssistantEventListener;

// What came of an action.
struct PhHomeAssistantAnswer {
  enum class Is { Done, Failed, NotSent };
  Is is = Is::NotSent;
  PhArchive response; // of an action that gives one
  std::string error;
};

// A Home Assistant, as this project talks to it: one connection, which every
// node that names the asset shares. It is kept while anything uses it, and made
// again when it is lost.
//
// It knows all entities its user may see, as Home Assistant's own pages do, so
// that they can be offered by name. What it is asked to do while there is no
// connection is not done later: a lamp is not to come on by itself after ten
// minutes.
class PhHomeAssistantResource : public PhDeviceResource {
public:
  struct Impl;

  PhHomeAssistantResource();
  ~PhHomeAssistantResource() override;

  // As a browser has it: http://192.168.1.10:8123.
  std::string url() const;
  void setUrl(const std::string &url);
  // Those found on the network so far, as "url\tname" lines, and a look for
  // more, which takes a second: the url is said to change when there are.
  std::string urlOptions() const;
  // The name of its access token among this machine's secrets.
  std::string credential() const;
  void setCredential(const std::string &credential);
  bool verifyCertificate() const;
  void setVerifyCertificate(bool verify);
  std::string caFile() const;
  void setCaFile(const std::string &path);
  // Whether actions on locks and alarms are sent.
  bool allowSecurityActions() const;
  void setAllowSecurityActions(bool allow);

  std::string
  serverVersion() const; // of Home Assistant; empty before it said so

  // The entity as it was last heard of; null for one there is none of. Any
  // thread, as all below.
  std::shared_ptr<const PhHomeAssistantState>
  find(const std::string &entity) const;
  // Its state ("on", "21.5") or one of its attributes, for scripts; nothing
  // while it is not known.
  PhVariant value(const std::string &entity,
                  const std::string &attribute) const;
  // As "id\tname" lines, for dropdowns: the entities, those of one domain when
  // there are any, and the actions.
  std::string entityOptions(const std::string &domain = {}) const;
  std::string actionOptions() const;
  // The attributes the entity has now, one per line.
  std::string attributeOptions(const std::string &entity) const;

  // What becomes of `entity`, kept in the listener until taken. First how it is
  // now, when that is known.
  std::unique_ptr<PhHomeAssistantListener> listen(const std::string &entity);
  // Why nothing is heard of `entity`: there is none. Empty when there is no
  // such reason, or no connection to ask.
  std::string entityError(const std::string &entity) const;

  // What happens from now on that `event` names (PhHomeAssistantEvent). What
  // does while there is no connection is not heard of later either: a doorbell
  // is not to ring ten minutes after.
  std::unique_ptr<PhHomeAssistantEventListener>
  listenToEvent(const std::string &event);
  // Why nothing is heard of `event`; empty as above.
  std::string eventError(const std::string &event) const;
  // The entities that stand for events, and the types many homes have.
  std::string eventOptions() const;

  // Has it done, and waits for the answer: until the action is over, which for
  // a script may be long. Not on the main thread.
  PhHomeAssistantAnswer call(const PhHomeAssistantCall &call,
                             std::chrono::milliseconds timeout,
                             std::stop_token stop = {});
  // The same without waiting, for scripts and the MCP tools: `data` is an
  // object, or its JSON. False when it was not sent; what fails later is
  // logged.
  bool callAction(const std::string &action, const std::string &entity,
                  const PhVariant &data);

  // A person signs in to it in this machine's browser, and the access token
  // that gives is kept as the secret `credential` names. The page is opened by
  // itself; the answer has its address too, as JSON (ok, url, error).
  std::string signIn();
  void cancelSignIn();

  // Tries again at once, also after the token was refused.
  void reconnect();

  // Testing: how long the other end may be silent before it is asked whether it
  // is there, and then to answer.
  void setTestPace(std::chrono::milliseconds quiet,
                   std::chrono::milliseconds answer);
  // Testing: the address of the one network to look for others on.
  void setTestNetwork(const PhIpAddress &only);

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
  std::chrono::milliseconds retryInterval() const override;
  void onEnable() override;
  void onDisable() override;

private:
  struct Search;
  struct SignIn;
  void finishSignIn(const std::string &credential, const std::string &token,
                    const std::string &error);

  std::shared_ptr<Impl> _impl;
  std::unique_ptr<Search> _search;
  std::unique_ptr<SignIn> _signIn;
};

class PhHomeAssistantListener {
public:
  PhHomeAssistantListener(std::shared_ptr<PhHomeAssistantResource::Impl> impl,
                          const std::string &entity);
  ~PhHomeAssistantListener();
  PhHomeAssistantListener(const PhHomeAssistantListener &) = delete;
  PhHomeAssistantListener &operator=(const PhHomeAssistantListener &) = delete;

  // What happened since taken last, oldest first. Any thread.
  std::vector<PhHomeAssistantNews> take();

private:
  std::shared_ptr<PhHomeAssistantResource::Impl> _impl;
  std::shared_ptr<PhHomeAssistantInboxes::Inbox> _inbox;
};

class PhHomeAssistantEventListener {
public:
  PhHomeAssistantEventListener(
      std::shared_ptr<PhHomeAssistantResource::Impl> impl, std::string event);
  ~PhHomeAssistantEventListener();
  PhHomeAssistantEventListener(const PhHomeAssistantEventListener &) = delete;
  PhHomeAssistantEventListener &
  operator=(const PhHomeAssistantEventListener &) = delete;

  // What happened since taken last, oldest first. Any thread.
  std::vector<PhHomeAssistantEvent> take();

private:
  std::shared_ptr<PhHomeAssistantResource::Impl> _impl;
  std::string _event;
  std::shared_ptr<PhHomeAssistantEventInboxes::Inbox> _inbox;
};
