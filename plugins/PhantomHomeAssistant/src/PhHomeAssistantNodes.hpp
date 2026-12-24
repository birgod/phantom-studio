#pragma once

#include <core/PhDiagnostic.hpp>
#include <core/PhRef.hpp>
#include <graph/PhGraphNode.hpp>
#include <graph/PhRequestGraphNode.hpp>
#include "PhHomeAssistantResource.hpp"

#include <deque>
#include <memory>
#include <optional>
#include <string>

// An entity as it is, or one of its attributes, and `changed` whenever that is
// another: one a step, so none is lost. What it was as the graph started is no
// change, nor is a device that cannot be reached for a while and then is what
// it was.
// Out: "value" (a number, a truth value or a text; the last one known),
// "text" (the state as Home Assistant has it), "attributes" (json),
// "available", "error", "changed" (exec). In a OneShot Graph Scene each change
// starts a run.
class PhHomeAssistantStateNode : public PhGraphNode {
public:
  PhHomeAssistantStateNode();
  ~PhHomeAssistantStateNode() override;

  PhRef<PhHomeAssistantResource> home() const;
  void setHome(PhRef<PhHomeAssistantResource> home);
  const std::string &entity() const { return _entity; }
  void setEntity(const std::string &entity);
  const std::string &attribute() const { return _attribute; }
  void setAttribute(const std::string &attribute);
  std::string entityOptions() const;
  std::string attributeOptions() const;

  void process() override;
  bool needsGraphTick() const override { return _listener != nullptr; }
  void startRun(const PhVariant &event) override;

protected:
  void onStart() override;
  void onStop() override;

private:
  void listenAgain();
  bool take(const PhHomeAssistantNews &news);
  void give(const PhVariant &event);

  PhRef<PhHomeAssistantResource> _home;
  std::string _entity;
  std::string _attribute;
  bool _listens = false; // between start and stop, unless a run's instance
  std::unique_ptr<PhHomeAssistantListener> _listener;
  std::deque<PhHomeAssistantNews> _arrived;
  std::optional<PhArchive> _known; // the value last known
  bool _isThere = false;           // and reachable
  bool _wasBlank = false;          // reachable, but without a value
};

// Has Home Assistant do something -- switch.turn_on, media_player.volume_set --
// when triggered, and says when it is done. Triggered again before that, it
// does it once more after, with what its inputs are then. In: "trigger" (exec),
// "entity" (in place of the property), "data" (json). Out: "response" (json, of
// an action that gives one), "error", "done" and "failed" (exec).
class PhHomeAssistantActionNode : public PhRequestGraphNode {
public:
  PhHomeAssistantActionNode();
  ~PhHomeAssistantActionNode() override;

  PhRef<PhHomeAssistantResource> home() const;
  void setHome(PhRef<PhHomeAssistantResource> home);
  const std::string &action() const;
  void setAction(const std::string &action);
  const std::string &entity() const;
  void setEntity(const std::string &entity);
  const std::string &data() const;
  void setData(const std::string &data);
  float timeout() const;
  void setTimeout(float seconds);
  std::string actionOptions() const;
  std::string entityOptions() const;
  PhDiagnostic status() const;

protected:
  bool prepareJob() override;
  PhRequestOutcome runRequest() override;
  void publishResult() override;
  void onProcessTick() override;
  void onAsyncReset() override;

private:
  struct Impl;
  std::unique_ptr<Impl> _impl;
};
