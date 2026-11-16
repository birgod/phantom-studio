#pragma once

#include <scene/graph/PhGraphNode.hpp>
#include "PhDdsDomain.hpp"

#include <atomic>
#include <cstdint>
#include <memory>
#include <mutex>
#include <string>
#include <vector>

// DDS topics as graph nodes. Every node joins its `domain` (one participant
// per domain, shared) when the graph starts, and keeps trying every second
// while it cannot use its topic yet; "status" says why.
//
// ROS 2 topics are DDS topics: "/chatter" is "rt/chatter" on the wire, in
// type "std_msgs::msg::dds_::String_".
class PhDdsNode : public PhGraphNode {
public:
  int getDomain() const { return _domain; }
  void setDomain(int domain);
  const std::string &getTopic() const { return _topic; }
  void setTopic(const std::string &topic);
  // "reliable", "best effort" or "transient local".
  const std::string &getQos() const { return _qos; }
  void setQos(const std::string &qos);

  // Topics the domain carries, "topic\ttopic  (type)" per line
  // (options_method).
  std::string getTopicListStr() const;
  std::string getQosListStr() const { return phDdsQosOptions(); }
  std::string getStatus() const;

  void onStart() override;
  void onStop() override;

protected:
  PhDdsNode(const char *name, std::string qos);
  void onUnload() override;

  // Makes the endpoint when there is none (or the settings changed), at
  // most once a second; false while there is none.
  bool ready();
  // Builds the endpoint on `domain`; false with `error` said.
  virtual bool open(PhDdsDomain &domain, std::string &error) = 0;
  virtual void close() = 0;
  void reopen() { _stale = true; }
  void setStatus(std::string status);
  // What the type comes from, for the nodes that take any.
  std::string typeListStr(const std::string &chosen) const;

private:
  int _domain = 0;
  std::string _topic;
  std::string _qos;
  std::atomic<bool> _stale{true};
  bool _open = false;
  int64_t _lastTryNs = 0;
  mutable std::mutex _statusMutex;
  std::string _status = "not started";
};

// Source node: samples on `topic`, in any type, as JSON on "message" (and
// the fields listed in "fields" on pins of their own). The type is the one
// the publisher announces; or, with `idl`, the one an IDL file defines.
class PhDdsSubscribeNode : public PhDdsNode {
public:
  PhDdsSubscribeNode();
  ~PhDdsSubscribeNode() override;

  const std::string &getType() const { return _type; }
  void setType(const std::string &type);
  const std::string &getIdl() const { return _idl; }
  void setIdl(const std::string &idl);
  const std::vector<std::string> &getFields() const { return _fields; }
  void setFields(const std::vector<std::string> &fields);
  bool getQueue() const { return _queue; }
  void setQueue(bool queue);

  std::string getTypeListStr() const { return typeListStr(_type); }

  void process() override;

protected:
  bool open(PhDdsDomain &domain, std::string &error) override;
  void close() override;

private:
  std::string _type;
  std::string _idl;
  std::vector<std::string> _fields;
  bool _queue = false;
  std::unique_ptr<PhDdsReader> _reader;
};

// Action node: publishes "message" (JSON; members left out at their
// defaults) with each field pin's value put in on top, when triggered.
class PhDdsPublishNode : public PhDdsNode {
public:
  PhDdsPublishNode();
  ~PhDdsPublishNode() override;

  const std::string &getType() const { return _type; }
  void setType(const std::string &type);
  const std::string &getIdl() const { return _idl; }
  void setIdl(const std::string &idl);
  const std::vector<std::string> &getFields() const { return _fields; }
  void setFields(const std::vector<std::string> &fields);

  std::string getTypeListStr() const { return typeListStr(_type); }
  // A sample of the type with every member at its default, as JSON.
  std::string getMessageTemplate() const;

  void process() override;

protected:
  bool open(PhDdsDomain &domain, std::string &error) override;
  void close() override;

private:
  std::string _type;
  std::string _idl;
  std::vector<std::string> _fields;
  std::unique_ptr<PhDdsWriter> _writer;
};

// Sends `data` (bytes, as Pack Binary or Encode Point Cloud make them) on
// `topic` as a phantom::Bytes sample: whenever data changes, or with
// something wired into `send`, when that fires.
class PhDdsSendNode : public PhDdsNode {
public:
  PhDdsSendNode();
  ~PhDdsSendNode() override;
  void process() override;

protected:
  bool open(PhDdsDomain &domain, std::string &error) override;
  void close() override;

private:
  std::unique_ptr<PhDdsWriter> _writer;
  uint64_t _seenSend = 0;
};

// What a Send node (or anything writing phantom::Bytes) sends on `topic`:
// the latest on `data` each step and how many came; with `queue`, one a
// step, in order.
class PhDdsReceiveNode : public PhDdsNode {
public:
  PhDdsReceiveNode();
  ~PhDdsReceiveNode() override;
  bool getQueue() const { return _queue; }
  void setQueue(bool queue);
  void process() override;

protected:
  bool open(PhDdsDomain &domain, std::string &error) override;
  void close() override;

private:
  bool _queue = false;
  std::unique_ptr<PhDdsReader> _reader;
};
