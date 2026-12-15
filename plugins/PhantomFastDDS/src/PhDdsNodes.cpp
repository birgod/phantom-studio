#include "PhDdsNodes.hpp"

#include <core/PhFrameStamp.hpp>
#include <reflection/PhReflection.hpp>
#include <scene/graph/PhGraphPort.hpp>
#include "PhDdsJson.hpp"

#include <algorithm>

#include <fastdds/dds/xtypes/dynamic_types/DynamicDataFactory.hpp>

using eprosima::fastdds::dds::ByteSeq;
using eprosima::fastdds::dds::DynamicData;
using eprosima::fastdds::dds::DynamicDataFactory;
using eprosima::fastdds::dds::DynamicType;
using eprosima::fastdds::dds::RETCODE_OK;

namespace {

constexpr int64_t kRetryNs = 1'000'000'000;
// What a queueing reader keeps between steps; older samples go.
constexpr int kQueueDepth = 256;

// The field pins a node should have: one per path listed, whatever pins of
// its own it has besides. A path that stays keeps its pin, and what it is
// wired to.
void syncFieldPins(PhGraphNode &node, const std::vector<std::string> &fields,
                   bool inputs, const std::vector<std::string> &fixed) {
  std::vector<std::string> wanted;
  for (const auto &field : fields)
    if (!field.empty() && std::ranges::find(fixed, field) == fixed.end() &&
        std::ranges::find(wanted, field) == wanted.end())
      wanted.push_back(field);
  for (auto *port : inputs ? node.getInputs() : node.getOutputs()) {
    const std::string &name = port->getName();
    if (std::ranges::find(fixed, name) == fixed.end() &&
        std::ranges::find(wanted, name) == wanted.end())
      node.removePort(port);
  }
  for (const auto &name : wanted)
    if (!(inputs ? node.findInput(name) : node.findOutput(name))) {
      if (inputs)
        node.addInput(name, "any");
      else
        node.addOutput(name, "any");
    }
}

std::string plural(int n, const char *what) {
  return std::to_string(n) + " " + what + (n == 1 ? "" : "s");
}

uint32_t domainIdOf(int domain) {
  return static_cast<uint32_t>(std::max(domain, 0));
}

} // namespace

// ── Common ──────────────────────────────────────────────────────────────────

PhDdsNode::PhDdsNode(const char *name, std::string qos) : _qos(std::move(qos)) {
  setName(name);
}

void PhDdsNode::setDomain(int domain) {
  domain = std::clamp(domain, 0, 232);
  if (_domain == domain)
    return;
  _domain = domain;
  reopen();
  notifyPropertyChanged("domain");
}

void PhDdsNode::setTopic(const std::string &topic) {
  if (_topic == topic)
    return;
  _topic = topic;
  reopen();
  notifyPropertyChanged("topic");
}

void PhDdsNode::setQos(const std::string &qos) {
  if (_qos == qos)
    return;
  _qos = qos;
  reopen();
  notifyPropertyChanged("qos");
}

std::string PhDdsNode::getTopicListStr() const {
  std::string list = "\t(none)";
  bool listed = _topic.empty();
  std::string ignored;
  if (auto domain = PhDdsDomain::acquire(domainIdOf(_domain), ignored))
    for (const PhDdsTopicInfo &topic : domain->topics()) {
      std::string counts;
      if (topic.writers)
        counts += ", " + plural(topic.writers, "writer");
      if (topic.readers)
        counts += ", " + plural(topic.readers, "reader");
      list += "\n" + topic.name + "\t" + topic.name + "  (" + topic.type +
              counts + ")";
      listed = listed || topic.name == _topic;
    }
  if (!listed)
    list += "\n" + _topic + "\t" + _topic + "  (not seen)";
  return list;
}

std::string PhDdsNode::typeListStr(const std::string &chosen) const {
  std::string list = "\t(from the topic)";
  std::vector<std::string> listed;
  std::string ignored;
  if (auto domain = PhDdsDomain::acquire(domainIdOf(_domain), ignored)) {
    const auto topics = domain->topics();
    for (const PhDdsTopicInfo &topic : topics)
      if (topic.name == _topic) {
        list +=
            "\n" + topic.type + "\t" + topic.type + "  (on " + topic.name + ")";
        listed.push_back(topic.type);
      }
    for (const PhDdsTopicInfo &topic : topics)
      if (std::ranges::find(listed, topic.type) == listed.end()) {
        list += "\n" + topic.type + "\t" + topic.type;
        listed.push_back(topic.type);
      }
  }
  if (!chosen.empty() && std::ranges::find(listed, chosen) == listed.end())
    list += "\n" + chosen + "\t" + chosen + "  (not seen)";
  return list;
}

std::string PhDdsNode::getStatus() const {
  std::lock_guard<std::mutex> lock(_statusMutex);
  return _status;
}

void PhDdsNode::setStatus(std::string status) {
  std::lock_guard<std::mutex> lock(_statusMutex);
  _status = std::move(status);
}

void PhDdsNode::onStart() {
  _stale = true;
  _lastTryNs = 0;
  ready();
}

void PhDdsNode::onStop() {
  close();
  _open = false;
  setStatus("stopped");
}

void PhDdsNode::onUnload() {
  close();
  _open = false;
}

bool PhDdsNode::ready() {
  if (_open && !_stale)
    return true;
  const int64_t now = PhFrameStamp::now();
  if (_lastTryNs && now - _lastTryNs < kRetryNs)
    return false;
  _lastTryNs = now;
  _stale = false;
  close();
  _open = false;
  std::string error;
  if (_topic.empty()) {
    setStatus("no topic");
    return false;
  }
  auto domain = PhDdsDomain::acquire(domainIdOf(_domain), error);
  if (!domain || !open(*domain, error)) {
    setStatus(error);
    return false;
  }
  _open = true;
  return true;
}

// ── Subscribe ──────────────────────────────────────────────────────────────

namespace {
const std::vector<std::string> kSubscribeOutputs = {"message", "timestamp",
                                                    "count", "received"};
const std::vector<std::string> kPublishInputs = {"trigger", "message"};
} // namespace

PhDdsSubscribeNode::PhDdsSubscribeNode()
    : PhDdsNode("DDS Subscribe", "best effort") {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("message", "string");
  addOutput("timestamp", "number");
  addOutput("count", "number");
  addExecOutput("received");
}

PhDdsSubscribeNode::~PhDdsSubscribeNode() { close(); }

void PhDdsSubscribeNode::setType(const std::string &type) {
  if (_type == type)
    return;
  _type = type;
  reopen();
  notifyPropertyChanged("type");
}

void PhDdsSubscribeNode::setIdl(const std::string &idl) {
  if (_idl == idl)
    return;
  _idl = idl;
  reopen();
  notifyPropertyChanged("idl");
}

void PhDdsSubscribeNode::setFields(const std::vector<std::string> &fields) {
  if (_fields == fields)
    return;
  _fields = fields;
  syncFieldPins(*this, fields, /*inputs=*/false, kSubscribeOutputs);
  notifyPropertyChanged("fields");
}

void PhDdsSubscribeNode::setQueue(bool queue) {
  if (_queue == queue)
    return;
  _queue = queue;
  reopen();
  notifyPropertyChanged("queue");
}

bool PhDdsSubscribeNode::open(PhDdsDomain &domain, std::string &error) {
  DynamicType::_ref_type type;
  if (!domain.resolveType({getTopic(), _type, _idl}, type, error))
    return false;
  _reader = domain.createReader(getTopic(), type, phDdsQos(getQos()),
                                _queue ? kQueueDepth : 1, error);
  if (!_reader)
    return false;
  setStatus("subscribed to " + getTopic() + " as " +
            type->get_name().to_string());
  return true;
}

void PhDdsSubscribeNode::close() { _reader.reset(); }

void PhDdsSubscribeNode::process() {
  if (!ready())
    return;
  DynamicData::_ref_type sample;
  size_t came = 0;
  if (_queue) {
    if (_reader->take(sample))
      came = 1;
  } else {
    DynamicData::_ref_type next;
    while (_reader->take(next)) {
      sample = next;
      ++came;
    }
  }
  findOutput("count")->setValue(PhVariant(static_cast<double>(came)));
  if (!sample)
    return; // the pins keep the last message
  PhArchive json;
  std::string error;
  if (!PhDdsJson::toJson(sample, json, error)) {
    setStatus(error);
    return;
  }
  findOutput("message")->setValue(PhVariant(json.toJson()));
  findOutput("timestamp")
      ->setValue(PhVariant(static_cast<double>(PhFrameStamp::now()) * 1e-9));
  for (const auto &path : _fields)
    if (auto *pin = findOutput(path)) {
      const PhArchive *field = PhDdsJson::find(json, path);
      pin->setValue(field ? PhDdsJson::toVariant(*field) : PhVariant());
    }
  trigger("received");
}

// ── Publish ────────────────────────────────────────────────────────────────

PhDdsPublishNode::PhDdsPublishNode() : PhDdsNode("DDS Publish", "reliable") {
  setExecutionPolicy(PhGraphExecutionPolicy::OnExecute);
  addExecInput("trigger");
  addInput("message", "string");
  addExecOutput("done");
  addExecOutput("failed");
  addOutput("error", "string");
}

PhDdsPublishNode::~PhDdsPublishNode() { close(); }

void PhDdsPublishNode::setType(const std::string &type) {
  if (_type == type)
    return;
  _type = type;
  reopen();
  notifyPropertyChanged("type");
}

void PhDdsPublishNode::setIdl(const std::string &idl) {
  if (_idl == idl)
    return;
  _idl = idl;
  reopen();
  notifyPropertyChanged("idl");
}

void PhDdsPublishNode::setFields(const std::vector<std::string> &fields) {
  if (_fields == fields)
    return;
  _fields = fields;
  syncFieldPins(*this, fields, /*inputs=*/true, kPublishInputs);
  notifyPropertyChanged("fields");
}

std::string PhDdsPublishNode::getMessageTemplate() const {
  if (getTopic().empty() && _idl.empty())
    return {};
  std::string error;
  auto domain = PhDdsDomain::acquire(domainIdOf(getDomain()), error);
  DynamicType::_ref_type type;
  if (!domain || !domain->resolveType({getTopic(), _type, _idl}, type, error))
    return error;
  return PhDdsJson::defaults(type).toJson(2);
}

bool PhDdsPublishNode::open(PhDdsDomain &domain, std::string &error) {
  DynamicType::_ref_type type;
  if (!domain.resolveType({getTopic(), _type, _idl}, type, error))
    return false;
  _writer = domain.createWriter(getTopic(), type, phDdsQos(getQos()), error);
  if (!_writer)
    return false;
  setStatus("publishing on " + getTopic() + " as " +
            type->get_name().to_string());
  return true;
}

void PhDdsPublishNode::close() { _writer.reset(); }

void PhDdsPublishNode::process() {
  std::string error;
  bool ok = ready();
  if (!ok)
    error = getStatus();
  // Nothing wired in is a message at its defaults.
  PhArchive message;
  if (ok) {
    const PhVariant &input = findInput("message")->value();
    const std::string text =
        input.isValid() && !input.isNull() ? input.toString() : std::string();
    if (text.find_first_not_of(" \t\r\n") != std::string::npos) {
      bool parsed = false;
      message = PhArchive::fromJson(text, &parsed);
      if (!parsed) {
        ok = false;
        error = "\"message\" is not JSON";
      }
    }
  }
  for (const auto &path : _fields) {
    if (!ok)
      break;
    if (auto *pin = findInput(path); pin && pin->value().isValid())
      ok = PhDdsJson::assign(message, path,
                             PhDdsJson::fromVariant(pin->value()), error);
  }
  DynamicData::_ref_type sample;
  if (ok)
    ok = PhDdsJson::fromJson(message, _writer->type(), sample, error) &&
         _writer->write(sample, error);
  findOutput("error")->setValue(PhVariant(ok ? std::string() : error));
  if (ok) {
    setStatus("published on " + getTopic() + " (" +
              plural(_writer->matched(), "reader") + ")");
    trigger("done");
  } else {
    setStatus(error);
    trigger("failed");
  }
}

// ── Send (bytes) ───────────────────────────────────────────────────────────

PhDdsSendNode::PhDdsSendNode() : PhDdsNode("DDS Send", "reliable") {
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addExecInput("send");
  addInput("data", "string");
  addOutput("success", "bool");
  addOutput("error", "string");
  addExecOutput("sent");
  addExecOutput("failed");
}

PhDdsSendNode::~PhDdsSendNode() { close(); }

bool PhDdsSendNode::open(PhDdsDomain &domain, std::string &error) {
  _writer = domain.createWriter(getTopic(), phDdsBytesType(),
                                phDdsQos(getQos()), error);
  if (!_writer)
    return false;
  setStatus("sending on " + getTopic());
  return true;
}

void PhDdsSendNode::close() { _writer.reset(); }

void PhDdsSendNode::process() {
  if (wiredInto("send")) {
    const uint64_t now = findInput("send")->revision();
    if (now == _seenSend)
      return;
    _seenSend = now;
  }
  std::string error;
  bool ok = ready();
  if (!ok) {
    error = getStatus();
  } else {
    const std::string bytes = findInput("data")->value().toString();
    DynamicData::_ref_type sample =
        DynamicDataFactory::get_instance()->create_data(_writer->type());
    const ByteSeq data(bytes.begin(), bytes.end());
    ok = sample->set_byte_values(sample->get_member_id_by_name("data"), data) ==
         RETCODE_OK;
    if (!ok)
      error = "cannot fill the sample";
    ok = ok && _writer->write(sample, error);
  }
  findOutput("success")->setValue(PhVariant(ok));
  findOutput("error")->setValue(PhVariant(ok ? std::string() : error));
  trigger(ok ? "sent" : "failed");
}

// ── Receive (bytes) ────────────────────────────────────────────────────────

PhDdsReceiveNode::PhDdsReceiveNode() : PhDdsNode("DDS Receive", "best effort") {
  setExecutionPolicy(PhGraphExecutionPolicy::EveryFrame);
  addOutput("data", "string");
  addOutput("count", "number");
  addExecOutput("received");
}

PhDdsReceiveNode::~PhDdsReceiveNode() { close(); }

void PhDdsReceiveNode::setQueue(bool queue) {
  if (_queue == queue)
    return;
  _queue = queue;
  reopen();
  notifyPropertyChanged("queue");
}

bool PhDdsReceiveNode::open(PhDdsDomain &domain, std::string &error) {
  _reader =
      domain.createReader(getTopic(), phDdsBytesType(), phDdsQos(getQos()),
                          _queue ? kQueueDepth : 1, error);
  if (!_reader)
    return false;
  setStatus("receiving on " + getTopic());
  return true;
}

void PhDdsReceiveNode::close() { _reader.reset(); }

void PhDdsReceiveNode::process() {
  if (!ready())
    return;
  DynamicData::_ref_type sample;
  size_t came = 0;
  if (_queue) {
    if (_reader->take(sample))
      came = 1;
  } else {
    DynamicData::_ref_type next;
    while (_reader->take(next)) {
      sample = next;
      ++came;
    }
  }
  findOutput("count")->setValue(PhVariant(static_cast<double>(came)));
  if (!sample)
    return;
  ByteSeq data;
  if (sample->get_byte_values(data, sample->get_member_id_by_name("data")) !=
      RETCODE_OK) {
    setStatus("a sample on " + getTopic() + " could not be read");
    return;
  }
  findOutput("data")->setValue(
      PhVariant(std::string(data.begin(), data.end())));
  trigger("received");
}

// ── Reflection ─────────────────────────────────────────────────────────────

PH_REGISTRATION {
  PhType<PhDdsNode>("DdsNode")
      .module("FastDDS")
      .base_class<PhGraphNode>()
      .method("getTopicListStr", &PhDdsNode::getTopicListStr)
      .method("getQosListStr", &PhDdsNode::getQosListStr)
      .property("domain", &PhDdsNode::getDomain, &PhDdsNode::setDomain)
      .meta(PhMeta::Min, 0)
      .meta(PhMeta::Max, 232)
      .meta(PhMeta::Description,
            "The DDS domain to join: 0 unless the other side says otherwise "
            "(ROS_DOMAIN_ID for ROS 2).")
      .property(
          "topic", [](const PhDdsNode &n) { return n.getTopic(); },
          [](PhDdsNode &n, const std::string &v) { n.setTopic(v); })
      .meta("options_method", "getTopicListStr")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description,
            "The DDS topic. A ROS 2 topic \"/chatter\" is \"rt/chatter\".")
      .property(
          "qos", [](const PhDdsNode &n) { return n.getQos(); },
          [](PhDdsNode &n, const std::string &v) { n.setQos(v); })
      .meta("options_method", "getQosListStr")
      .meta(PhMeta::Description,
            "How samples are delivered. A best-effort reader takes from any "
            "writer; a reliable one only from reliable writers.")
      .readonly_property("status", &PhDdsNode::getStatus)
      .meta(PhMeta::Transient, true);

  const char *type =
      "The DDS type name, \"std_msgs::msg::dds_::String_\". Empty takes the "
      "type the topic is in.";
  const char *idl =
      "An IDL file defining the type, for a side that does not announce its "
      "definition. Its #includes are looked for beside it and in the folders "
      "above (a ROS 2 share folder works as it is); a ROS type's mangled name "
      "is matched to its IDL name.";

  using S = PhDdsSubscribeNode;
  PhType<S>("DdsSubscribeNode")
      .module("FastDDS")
      .constructor<>()
      .base_class<PhDdsNode>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta("label", std::string("DDS Subscribe"))
      .method("getTypeListStr", &S::getTypeListStr)
      .property(
          "type", [](const S &n) { return n.getType(); },
          [](S &n, const std::string &v) { n.setType(v); })
      .meta("options_method", "getTypeListStr")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description, type)
      .property(
          "idl", [](const S &n) { return n.getIdl(); },
          [](S &n, const std::string &v) { n.setIdl(v); })
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "IDL (*.idl)")
      .meta(PhMeta::Description, idl)
      .property(
          "fields", [](const S &n) { return n.getFields(); },
          [](S &n, const std::vector<std::string> &v) { n.setFields(v); })
      .meta(PhMeta::Description,
            "Members that get pins of their own, by path: \"linear.x\", "
            "\"header.frame_id\", \"position[2]\".")
      .property("queue", &S::getQueue, &S::setQueue)
      .meta(PhMeta::Description,
            "One sample a step, every one in order, rather than the latest.");

  using P = PhDdsPublishNode;
  PhType<P>("DdsPublishNode")
      .module("FastDDS")
      .constructor<>()
      .base_class<PhDdsNode>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta("label", std::string("DDS Publish"))
      .method("getTypeListStr", &P::getTypeListStr)
      .property(
          "type", [](const P &n) { return n.getType(); },
          [](P &n, const std::string &v) { n.setType(v); })
      .meta("options_method", "getTypeListStr")
      .meta(PhMeta::Widget, "editableOptions")
      .meta(PhMeta::Description, type)
      .property(
          "idl", [](const P &n) { return n.getIdl(); },
          [](P &n, const std::string &v) { n.setIdl(v); })
      .meta(PhMeta::Widget, "path")
      .meta(PhMeta::PathFilter, "IDL (*.idl)")
      .meta(PhMeta::Description, idl)
      .property(
          "fields", [](const P &n) { return n.getFields(); },
          [](P &n, const std::vector<std::string> &v) { n.setFields(v); })
      .meta(PhMeta::Description,
            "Members that get input pins of their own, by path: "
            "\"linear.x\". Their values go into the message on top of "
            "\"message\".")
      .readonly_property("messageTemplate", &P::getMessageTemplate)
      .meta(PhMeta::Transient, true)
      .meta(PhMeta::Widget, "multiline")
      .meta(PhMeta::Description,
            "A sample of the type with every member at its default: the "
            "members there are, and what \"message\" may hold.");

  PhType<PhDdsSendNode>("DdsSendNode")
      .module("FastDDS")
      .constructor<>()
      .base_class<PhDdsNode>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta("label", std::string("DDS Send"));

  PhType<PhDdsReceiveNode>("DdsReceiveNode")
      .module("FastDDS")
      .constructor<>()
      .base_class<PhDdsNode>()
      .type_meta(PhMeta::Category, "Network")
      .type_meta(PhMeta::LiveOnly, true)
      .type_meta("label", std::string("DDS Receive"))
      .property("queue", &PhDdsReceiveNode::getQueue,
                &PhDdsReceiveNode::setQueue)
      .meta(PhMeta::Description,
            "One sample a step, every one in order, rather than the latest.");
}
