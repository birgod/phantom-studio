#pragma once

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

#include <fastdds/dds/xtypes/dynamic_types/DynamicData.hpp>
#include <fastdds/dds/xtypes/dynamic_types/DynamicType.hpp>

namespace eprosima::fastdds::dds {
class DataReader;
class DataWriter;
} // namespace eprosima::fastdds::dds

// What a DDS domain carries, as this program has seen it.
struct PhDdsTopicInfo {
  std::string name;
  std::string type;
  int writers = 0;
  int readers = 0;
};

// How an endpoint delivers: what both sides must agree on to match.
enum class PhDdsQos {
  Reliable,       // every sample, resent when lost (commands, state)
  BestEffort,     // the newest is enough (a stream of readings)
  TransientLocal, // reliable, and the last ones kept for late joiners
};
PhDdsQos phDdsQos(const std::string &name);
std::string phDdsQosOptions();

// Where a node's type comes from: the topic's own (as the other side
// announces it), or an IDL file. `type` picks one by name; empty takes the
// topic's.
struct PhDdsTypeRequest {
  std::string topic;
  std::string type;
  std::string idl;
};

class PhDdsDomain;

// A subscription to one topic: samples are taken from the graph's thread.
class PhDdsReader {
public:
  ~PhDdsReader();
  // The next sample waiting, or false. Old ones beyond the history depth
  // have gone already.
  bool take(eprosima::fastdds::dds::DynamicData::_ref_type &sample);
  int matched() const;
  const eprosima::fastdds::dds::DynamicType::_ref_type &type() const {
    return _type;
  }

private:
  friend class PhDdsDomain;
  std::shared_ptr<PhDdsDomain> _domain;
  eprosima::fastdds::dds::DataReader *_reader = nullptr;
  eprosima::fastdds::dds::DynamicType::_ref_type _type;
  std::string _topic;
};

class PhDdsWriter {
public:
  ~PhDdsWriter();
  bool write(const eprosima::fastdds::dds::DynamicData::_ref_type &sample,
             std::string &error);
  int matched() const;
  const eprosima::fastdds::dds::DynamicType::_ref_type &type() const {
    return _type;
  }

private:
  friend class PhDdsDomain;
  std::shared_ptr<PhDdsDomain> _domain;
  eprosima::fastdds::dds::DataWriter *_writer = nullptr;
  eprosima::fastdds::dds::DynamicType::_ref_type _type;
  std::string _topic;
};

// One participant per domain, shared by every node on it and kept until the
// plugin goes, so what it has discovered is there for the next node.
class PhDdsDomain : public std::enable_shared_from_this<PhDdsDomain> {
public:
  ~PhDdsDomain();

  static std::shared_ptr<PhDdsDomain> acquire(uint32_t domainId,
                                              std::string &error);
  // Every participant goes (and every endpoint with it). Endpoints still
  // held are dead from then on.
  static void shutdown();

  uint32_t id() const { return _id; }
  std::vector<PhDdsTopicInfo> topics() const;

  // The type `request` names, registered with this participant under the
  // name it is announced by. False with `error` while it cannot be had (the
  // topic not seen yet, say).
  bool resolveType(const PhDdsTypeRequest &request,
                   eprosima::fastdds::dds::DynamicType::_ref_type &type,
                   std::string &error);
  // A type this program defines itself.
  bool registerType(const eprosima::fastdds::dds::DynamicType::_ref_type &type,
                    std::string &error);

  // `type` must have been resolved or registered here.
  std::unique_ptr<PhDdsReader>
  createReader(const std::string &topic,
               const eprosima::fastdds::dds::DynamicType::_ref_type &type,
               PhDdsQos qos, int depth, std::string &error);
  std::unique_ptr<PhDdsWriter>
  createWriter(const std::string &topic,
               const eprosima::fastdds::dds::DynamicType::_ref_type &type,
               PhDdsQos qos, std::string &error);

  struct Impl;

private:
  friend class PhDdsReader;
  friend class PhDdsWriter;
  explicit PhDdsDomain(uint32_t id);

  uint32_t _id;
  std::unique_ptr<Impl> _impl;
};

// The type the byte nodes carry: struct phantom::Bytes { sequence<octet>
// data; }.
eprosima::fastdds::dds::DynamicType::_ref_type phDdsBytesType();
