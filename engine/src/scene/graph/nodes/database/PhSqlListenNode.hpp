#pragma once

#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "scene/graph/PhGraphNode.hpp"

#include <memory>
#include <string>

class PhDatabaseResource;

// Fires when the database sends a notification on `channel` (PostgreSQL's
// NOTIFY channel, 'payload' -- from a trigger, another program, a SQL Query
// with SELECT pg_notify(...)). Outputs: "channel", "payload", "received"
// (exec), "error". Notifications that arrive together come out one a frame,
// so none is lost.
class PH_API PhSqlListenNode : public PhGraphNode {
private:
  struct Impl;
  std::unique_ptr<Impl> _impl;

public:
  PhSqlListenNode();
  ~PhSqlListenNode() override;

  PhRef<PhDatabaseResource> database() const;
  void setDatabase(PhRef<PhDatabaseResource> database);
  const std::string &channel() const;
  void setChannel(const std::string &channel);

  void process() override;
  bool needsGraphTick() const override;

protected:
  void onStart() override;
  void onStop() override;
};
