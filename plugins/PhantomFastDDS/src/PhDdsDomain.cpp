#include "PhDdsDomain.hpp"

#include "PhDdsIdl.hpp"

#include <algorithm>
#include <map>
#include <mutex>
#include <shared_mutex>

#include <fastdds/dds/core/Types.hpp>
#include <fastdds/dds/domain/DomainParticipant.hpp>
#include <fastdds/dds/domain/DomainParticipantFactory.hpp>
#include <fastdds/dds/domain/DomainParticipantListener.hpp>
#include <fastdds/dds/domain/qos/DomainParticipantQos.hpp>
#include <fastdds/dds/publisher/DataWriter.hpp>
#include <fastdds/dds/publisher/Publisher.hpp>
#include <fastdds/dds/publisher/qos/DataWriterQos.hpp>
#include <fastdds/dds/subscriber/DataReader.hpp>
#include <fastdds/dds/subscriber/SampleInfo.hpp>
#include <fastdds/dds/subscriber/Subscriber.hpp>
#include <fastdds/dds/subscriber/qos/DataReaderQos.hpp>
#include <fastdds/dds/topic/Topic.hpp>
#include <fastdds/dds/topic/TypeSupport.hpp>
#include <fastdds/dds/xtypes/dynamic_types/DynamicDataFactory.hpp>
#include <fastdds/dds/xtypes/dynamic_types/DynamicPubSubType.hpp>
#include <fastdds/dds/xtypes/dynamic_types/DynamicTypeBuilder.hpp>
#include <fastdds/dds/xtypes/dynamic_types/DynamicTypeBuilderFactory.hpp>
#include <fastdds/dds/xtypes/dynamic_types/MemberDescriptor.hpp>
#include <fastdds/dds/xtypes/dynamic_types/TypeDescriptor.hpp>
#include <fastdds/dds/xtypes/type_representation/ITypeObjectRegistry.hpp>
#include <fastdds/rtps/common/Guid.hpp>

using namespace eprosima::fastdds::dds;
using eprosima::fastdds::rtps::GUID_t;
using eprosima::fastdds::rtps::ReaderDiscoveryStatus;
using eprosima::fastdds::rtps::WriterDiscoveryStatus;

// PhDdsModule.cpp: keeps this module mapped once Fast DDS runs in it.
void phDdsPinModule();

PhDdsQos phDdsQos(const std::string &name) {
  if (name == "best effort")
    return PhDdsQos::BestEffort;
  if (name == "transient local")
    return PhDdsQos::TransientLocal;
  return PhDdsQos::Reliable;
}

std::string phDdsQosOptions() {
  return "reliable\tReliable (commands, state)\n"
         "best effort\tBest effort (a stream of readings)\n"
         "transient local\tTransient local (latched: kept for late joiners)";
}

namespace {

struct Endpoint {
  std::string topic;
  std::string type;
  xtypes::TypeInformation typeInformation;
  bool hasTypeInformation = false;
  bool writer = false;
};

struct SharedTopic {
  Topic *topic = nullptr;
  int users = 0;
};

// The type, under another name: a ROS message's IDL names it
// "std_msgs::msg::String", the wire "std_msgs::msg::dds_::String_".
DynamicType::_ref_type renamed(const DynamicType::_ref_type &type,
                               const std::string &name) {
  TypeDescriptor::_ref_type descriptor{traits<TypeDescriptor>::make_shared()};
  if (type->get_descriptor(descriptor) != RETCODE_OK)
    return nullptr;
  uint32_t inherited = 0;
  if (descriptor->base_type())
    inherited = descriptor->base_type()->get_member_count();
  descriptor->name(name);
  auto builder =
      DynamicTypeBuilderFactory::get_instance()->create_type(descriptor);
  if (!builder)
    return nullptr;
  for (uint32_t i = inherited; i < type->get_member_count(); ++i) {
    DynamicTypeMember::_ref_type member;
    MemberDescriptor::_ref_type member_descriptor{
        traits<MemberDescriptor>::make_shared()};
    if (type->get_member_by_index(member, i) != RETCODE_OK ||
        member->get_descriptor(member_descriptor) != RETCODE_OK ||
        builder->add_member(member_descriptor) != RETCODE_OK)
      return nullptr;
  }
  return builder->build();
}

// "pkg::msg::dds_::Name_" -> "pkg::msg::Name"; anything else as it is.
std::string withoutRosMangling(const std::string &name) {
  const std::string marker = "::dds_::";
  const size_t at = name.find(marker);
  if (at == std::string::npos || name.empty() || name.back() != '_')
    return name;
  return name.substr(0, at) + "::" +
         name.substr(at + marker.size(), name.size() - at - marker.size() - 1);
}

} // namespace

struct PhDdsDomain::Impl : public DomainParticipantListener {
  DomainParticipant *participant = nullptr;
  Publisher *publisher = nullptr;
  Subscriber *subscriber = nullptr;

  // Shared by every use of the entities below; taken exclusively to delete
  // them all.
  std::shared_mutex life;
  bool closed = false;

  // Entities and types. Never held while Fast DDS calls back.
  std::mutex entities;
  std::map<std::string, SharedTopic> topics;
  std::map<std::string, DynamicType::_ref_type> types;

  // What discovery has told: the listener's own.
  mutable std::mutex discovered;
  std::map<GUID_t, Endpoint> endpoints;

  void remember(const GUID_t &guid, bool writer, const std::string &topic,
                const std::string &type,
                const xtypes::TypeInformationParameter &information) {
    Endpoint endpoint;
    endpoint.topic = topic;
    endpoint.type = type;
    endpoint.writer = writer;
    endpoint.hasTypeInformation = information.assigned();
    if (endpoint.hasTypeInformation)
      endpoint.typeInformation = information.type_information;
    std::lock_guard<std::mutex> lock(discovered);
    endpoints[guid] = std::move(endpoint);
  }

  void forget(const GUID_t &guid) {
    std::lock_guard<std::mutex> lock(discovered);
    endpoints.erase(guid);
  }

  void on_data_writer_discovery(DomainParticipant *,
                                WriterDiscoveryStatus reason,
                                const PublicationBuiltinTopicData &info,
                                bool &should_be_ignored) override {
    should_be_ignored = false;
    if (reason == WriterDiscoveryStatus::REMOVED_WRITER ||
        reason == WriterDiscoveryStatus::IGNORED_WRITER)
      forget(info.guid);
    else
      remember(info.guid, true, info.topic_name.to_string(),
               info.type_name.to_string(), info.type_information);
  }

  void on_data_reader_discovery(DomainParticipant *,
                                ReaderDiscoveryStatus reason,
                                const SubscriptionBuiltinTopicData &info,
                                bool &should_be_ignored) override {
    should_be_ignored = false;
    if (reason == ReaderDiscoveryStatus::REMOVED_READER ||
        reason == ReaderDiscoveryStatus::IGNORED_READER)
      forget(info.guid);
    else
      remember(info.guid, false, info.topic_name.to_string(),
               info.type_name.to_string(), info.type_information);
  }

  // The complete type another participant announced under `name`.
  DynamicType::_ref_type discoveredType(const std::string &name,
                                        std::string &error) const {
    std::vector<xtypes::TypeInformation> candidates;
    bool seen = false;
    {
      std::lock_guard<std::mutex> lock(discovered);
      for (const auto &[guid, endpoint] : endpoints)
        if (endpoint.type == name) {
          seen = true;
          if (endpoint.hasTypeInformation)
            candidates.push_back(endpoint.typeInformation);
        }
    }
    if (!seen) {
      error = "no one on this domain uses " + name + " yet";
      return nullptr;
    }
    if (candidates.empty()) {
      error = "the other side does not announce " + name +
              "'s definition: give an IDL file for it";
      return nullptr;
    }
    auto &registry =
        DomainParticipantFactory::get_instance()->type_object_registry();
    for (const auto &information : candidates) {
      xtypes::TypeObject object;
      const auto &complete = information.complete().typeid_with_size();
      if (complete.type_id()._d() == xtypes::TK_NONE ||
          registry.get_type_object(complete.type_id(), object) != RETCODE_OK)
        continue;
      auto builder =
          DynamicTypeBuilderFactory::get_instance()->create_type_w_type_object(
              object);
      if (auto type = builder ? builder->build() : nullptr)
        return type;
    }
    error = name + " is announced without its complete definition (member "
                   "names): give an IDL file for it";
    return nullptr;
  }

  // Called with `entities` held.
  bool registerLocked(const DynamicType::_ref_type &type, std::string &error) {
    const std::string name = type->get_name().to_string();
    if (types.count(name))
      return true;
    TypeSupport support(new DynamicPubSubType(type));
    if (support.register_type(participant, name) != RETCODE_OK) {
      error = "cannot register " + name +
              " (another definition by that "
              "name is in use here)";
      return false;
    }
    types[name] = type;
    return true;
  }

  // Called with `entities` held.
  Topic *useTopic(const std::string &name, const std::string &type,
                  std::string &error) {
    auto it = topics.find(name);
    if (it != topics.end()) {
      if (it->second.topic->get_type_name() != type) {
        error =
            name + " is in use here as " + it->second.topic->get_type_name();
        return nullptr;
      }
      ++it->second.users;
      return it->second.topic;
    }
    Topic *topic = participant->create_topic(name, type, TOPIC_QOS_DEFAULT);
    if (!topic) {
      error = "cannot make topic " + name;
      return nullptr;
    }
    topics[name] = {topic, 1};
    return topic;
  }

  // Called with `entities` held.
  void releaseTopic(const std::string &name) {
    auto it = topics.find(name);
    if (it == topics.end() || --it->second.users > 0)
      return;
    participant->delete_topic(it->second.topic);
    topics.erase(it);
  }
};

namespace {

std::mutex gDomainsMutex;
std::map<uint32_t, std::shared_ptr<PhDdsDomain>> gDomains;

} // namespace

PhDdsDomain::PhDdsDomain(uint32_t id)
    : _id(id), _impl(std::make_unique<Impl>()) {}

PhDdsDomain::~PhDdsDomain() = default;

std::shared_ptr<PhDdsDomain> PhDdsDomain::acquire(uint32_t domainId,
                                                  std::string &error) {
  std::lock_guard<std::mutex> lock(gDomainsMutex);
  if (auto it = gDomains.find(domainId); it != gDomains.end())
    return it->second;
  if (domainId > 232) {
    error = "a domain id is 0 to 232";
    return nullptr;
  }
  phDdsPinModule();
  std::shared_ptr<PhDdsDomain> domain(new PhDdsDomain(domainId));
  Impl &impl = *domain->_impl;
  auto factory = DomainParticipantFactory::get_instance();
  DomainParticipantQos qos = PARTICIPANT_QOS_DEFAULT;
  factory->get_default_participant_qos(qos);
  qos.name("Phantom Studio");
  // Discovery callbacks are not status-masked; nothing else is wanted here.
  impl.participant =
      factory->create_participant(domainId, qos, &impl, StatusMask::none());
  if (!impl.participant) {
    error = "cannot join DDS domain " + std::to_string(domainId);
    return nullptr;
  }
  impl.publisher = impl.participant->create_publisher(PUBLISHER_QOS_DEFAULT);
  impl.subscriber = impl.participant->create_subscriber(SUBSCRIBER_QOS_DEFAULT);
  if (!impl.publisher || !impl.subscriber) {
    impl.participant->delete_contained_entities();
    factory->delete_participant(impl.participant);
    impl.participant = nullptr;
    error = "cannot set up DDS domain " + std::to_string(domainId);
    return nullptr;
  }
  gDomains[domainId] = domain;
  return domain;
}

void PhDdsDomain::shutdown() {
  std::map<uint32_t, std::shared_ptr<PhDdsDomain>> domains;
  {
    std::lock_guard<std::mutex> lock(gDomainsMutex);
    domains.swap(gDomains);
  }
  for (auto &[id, domain] : domains) {
    Impl &impl = *domain->_impl;
    std::unique_lock<std::shared_mutex> life(impl.life);
    if (impl.closed)
      continue;
    impl.closed = true;
    impl.participant->set_listener(nullptr);
    impl.participant->delete_contained_entities();
    DomainParticipantFactory::get_instance()->delete_participant(
        impl.participant);
    impl.participant = nullptr;
    std::lock_guard<std::mutex> entities(impl.entities);
    impl.topics.clear();
    impl.types.clear();
  }
}

std::vector<PhDdsTopicInfo> PhDdsDomain::topics() const {
  std::map<std::string, PhDdsTopicInfo> byName;
  {
    std::lock_guard<std::mutex> lock(_impl->discovered);
    for (const auto &[guid, endpoint] : _impl->endpoints) {
      PhDdsTopicInfo &info = byName[endpoint.topic];
      info.name = endpoint.topic;
      if (info.type.empty())
        info.type = endpoint.type;
      ++(endpoint.writer ? info.writers : info.readers);
    }
  }
  std::vector<PhDdsTopicInfo> list;
  for (auto &[name, info] : byName)
    list.push_back(std::move(info));
  return list;
}

bool PhDdsDomain::resolveType(const PhDdsTypeRequest &request,
                              DynamicType::_ref_type &type,
                              std::string &error) {
  type = nullptr;
  // The name the topic goes by on the wire, when the request does not say.
  std::string wanted = request.type;
  if (wanted.empty() && !request.topic.empty()) {
    // This program's own use of the topic first, then other participants'.
    {
      std::shared_lock<std::shared_mutex> life(_impl->life);
      std::lock_guard<std::mutex> lock(_impl->entities);
      if (auto it = _impl->topics.find(request.topic);
          it != _impl->topics.end())
        wanted = it->second.topic->get_type_name();
    }
    if (wanted.empty())
      for (const PhDdsTopicInfo &topic : topics())
        if (topic.name == request.topic)
          wanted = topic.type;
  }

  if (!request.idl.empty()) {
    std::vector<DynamicType::_ref_type> defined;
    if (!PhDdsIdl::load(request.idl, defined, error))
      return false;
    if (defined.empty()) {
      error = request.idl + " defines no structure";
      return false;
    }
    if (wanted.empty()) {
      // Nothing to go by: the file's main type, which IDL puts last.
      type = defined.back();
    } else {
      for (const auto &candidate : defined)
        if (candidate->get_name().to_string() == wanted)
          type = candidate;
      const std::string plain = withoutRosMangling(wanted);
      if (!type && plain != wanted)
        for (const auto &candidate : defined)
          if (candidate->get_name().to_string() == plain)
            type = renamed(candidate, wanted);
      if (!type) {
        error = request.idl + " does not define " + wanted;
        return false;
      }
    }
  } else {
    if (wanted.empty()) {
      error = request.topic.empty()
                  ? std::string("no topic")
                  : "nothing on " + request.topic +
                        " yet to take its type from (or name the type and an "
                        "IDL file)";
      return false;
    }
    {
      // One this program already uses.
      std::shared_lock<std::shared_mutex> life(_impl->life);
      std::lock_guard<std::mutex> lock(_impl->entities);
      if (auto it = _impl->types.find(wanted); it != _impl->types.end())
        type = it->second;
    }
    if (!type)
      type = _impl->discoveredType(wanted, error);
    if (!type)
      return false;
  }
  return registerType(type, error);
}

bool PhDdsDomain::registerType(const DynamicType::_ref_type &type,
                               std::string &error) {
  std::shared_lock<std::shared_mutex> life(_impl->life);
  if (_impl->closed) {
    error = "DDS has been shut down";
    return false;
  }
  std::lock_guard<std::mutex> lock(_impl->entities);
  if (!_impl->registerLocked(type, error))
    return false;
  return true;
}

namespace {

void applyCommon(PhDdsQos qos, ReliabilityQosPolicy &reliability,
                 DurabilityQosPolicy &durability) {
  reliability.kind = qos == PhDdsQos::BestEffort ? BEST_EFFORT_RELIABILITY_QOS
                                                 : RELIABLE_RELIABILITY_QOS;
  durability.kind = qos == PhDdsQos::TransientLocal
                        ? TRANSIENT_LOCAL_DURABILITY_QOS
                        : VOLATILE_DURABILITY_QOS;
}

} // namespace

std::unique_ptr<PhDdsReader>
PhDdsDomain::createReader(const std::string &topic,
                          const DynamicType::_ref_type &type, PhDdsQos qos,
                          int depth, std::string &error) {
  std::shared_lock<std::shared_mutex> life(_impl->life);
  if (_impl->closed) {
    error = "DDS has been shut down";
    return nullptr;
  }
  std::lock_guard<std::mutex> lock(_impl->entities);
  if (!_impl->registerLocked(type, error))
    return nullptr;
  Topic *shared = _impl->useTopic(topic, type->get_name().to_string(), error);
  if (!shared)
    return nullptr;
  DataReaderQos readerQos = DATAREADER_QOS_DEFAULT;
  _impl->subscriber->get_default_datareader_qos(readerQos);
  applyCommon(qos, readerQos.reliability(), readerQos.durability());
  readerQos.history().kind = KEEP_LAST_HISTORY_QOS;
  readerQos.history().depth = std::max(depth, 1);
  // Whichever encoding the writer chose.
  readerQos.representation().m_value = {XCDR_DATA_REPRESENTATION,
                                        XCDR2_DATA_REPRESENTATION};
  DataReader *reader = _impl->subscriber->create_datareader(shared, readerQos);
  if (!reader) {
    _impl->releaseTopic(topic);
    error = "cannot subscribe to " + topic;
    return nullptr;
  }
  std::unique_ptr<PhDdsReader> handle(new PhDdsReader());
  handle->_domain = shared_from_this();
  handle->_reader = reader;
  handle->_type = type;
  handle->_topic = topic;
  return handle;
}

std::unique_ptr<PhDdsWriter>
PhDdsDomain::createWriter(const std::string &topic,
                          const DynamicType::_ref_type &type, PhDdsQos qos,
                          std::string &error) {
  std::shared_lock<std::shared_mutex> life(_impl->life);
  if (_impl->closed) {
    error = "DDS has been shut down";
    return nullptr;
  }
  std::lock_guard<std::mutex> lock(_impl->entities);
  if (!_impl->registerLocked(type, error))
    return nullptr;
  Topic *shared = _impl->useTopic(topic, type->get_name().to_string(), error);
  if (!shared)
    return nullptr;
  DataWriterQos writerQos = DATAWRITER_QOS_DEFAULT;
  _impl->publisher->get_default_datawriter_qos(writerQos);
  applyCommon(qos, writerQos.reliability(), writerQos.durability());
  writerQos.history().kind = KEEP_LAST_HISTORY_QOS;
  writerQos.history().depth = qos == PhDdsQos::TransientLocal ? 1 : 10;
  // XCDR1: what ROS 2 and older DDS programs read.
  writerQos.representation().m_value = {XCDR_DATA_REPRESENTATION};
  DataWriter *writer = _impl->publisher->create_datawriter(shared, writerQos);
  if (!writer) {
    _impl->releaseTopic(topic);
    error = "cannot publish on " + topic;
    return nullptr;
  }
  std::unique_ptr<PhDdsWriter> handle(new PhDdsWriter());
  handle->_domain = shared_from_this();
  handle->_writer = writer;
  handle->_type = type;
  handle->_topic = topic;
  return handle;
}

// ── Endpoints ──────────────────────────────────────────────────────────────

PhDdsReader::~PhDdsReader() {
  auto &impl = *_domain->_impl;
  std::shared_lock<std::shared_mutex> life(impl.life);
  if (impl.closed)
    return;
  std::lock_guard<std::mutex> lock(impl.entities);
  impl.subscriber->delete_datareader(_reader);
  impl.releaseTopic(_topic);
}

bool PhDdsReader::take(DynamicData::_ref_type &sample) {
  auto &impl = *_domain->_impl;
  std::shared_lock<std::shared_mutex> life(impl.life);
  if (impl.closed)
    return false;
  for (;;) {
    DynamicData::_ref_type data =
        DynamicDataFactory::get_instance()->create_data(_type);
    SampleInfo info;
    if (_reader->take_next_sample(&data, &info) != RETCODE_OK)
      return false;
    // Disposals and unregistrations carry no sample.
    if (info.valid_data) {
      sample = data;
      return true;
    }
  }
}

int PhDdsReader::matched() const {
  auto &impl = *_domain->_impl;
  std::shared_lock<std::shared_mutex> life(impl.life);
  if (impl.closed)
    return 0;
  SubscriptionMatchedStatus status;
  _reader->get_subscription_matched_status(status);
  return status.current_count;
}

PhDdsWriter::~PhDdsWriter() {
  auto &impl = *_domain->_impl;
  std::shared_lock<std::shared_mutex> life(impl.life);
  if (impl.closed)
    return;
  std::lock_guard<std::mutex> lock(impl.entities);
  impl.publisher->delete_datawriter(_writer);
  impl.releaseTopic(_topic);
}

bool PhDdsWriter::write(const DynamicData::_ref_type &sample,
                        std::string &error) {
  auto &impl = *_domain->_impl;
  std::shared_lock<std::shared_mutex> life(impl.life);
  if (impl.closed) {
    error = "DDS has been shut down";
    return false;
  }
  DynamicData::_ref_type data = sample;
  if (_writer->write(&data) != RETCODE_OK) {
    error = "cannot write on " + _topic;
    return false;
  }
  return true;
}

int PhDdsWriter::matched() const {
  auto &impl = *_domain->_impl;
  std::shared_lock<std::shared_mutex> life(impl.life);
  if (impl.closed)
    return 0;
  PublicationMatchedStatus status;
  _writer->get_publication_matched_status(status);
  return status.current_count;
}

// ── The byte nodes' type ───────────────────────────────────────────────────

DynamicType::_ref_type phDdsBytesType() {
  static const DynamicType::_ref_type type = [] {
    auto factory = DynamicTypeBuilderFactory::get_instance();
    TypeDescriptor::_ref_type descriptor{traits<TypeDescriptor>::make_shared()};
    descriptor->kind(TK_STRUCTURE);
    descriptor->name("phantom::Bytes");
    auto builder = factory->create_type(descriptor);
    MemberDescriptor::_ref_type member{traits<MemberDescriptor>::make_shared()};
    member->name("data");
    member->type(
        factory
            ->create_sequence_type(factory->get_primitive_type(TK_BYTE),
                                   static_cast<uint32_t>(LENGTH_UNLIMITED))
            ->build());
    builder->add_member(member);
    return builder->build();
  }();
  return type;
}
