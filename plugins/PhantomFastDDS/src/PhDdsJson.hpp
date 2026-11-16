#pragma once

#include <reflection/PhVariant.hpp>

#include <string>

#include <fastdds/dds/xtypes/dynamic_types/DynamicData.hpp>
#include <fastdds/dds/xtypes/dynamic_types/DynamicType.hpp>
#include <nlohmann/json.hpp>

// A DDS sample as the graph carries it: JSON in the OMG mapping (members by
// name, enums by their literal, sequences and arrays as lists).
namespace PhDdsJson {

using eprosima::fastdds::dds::DynamicData;
using eprosima::fastdds::dds::DynamicType;

// The sample as JSON; empty with `error` said when it cannot be.
bool toJson(const DynamicData::_ref_type &data, nlohmann::json &out,
            std::string &error);

// A sample of `type` from `json`. Members it leaves out keep their defaults,
// in nested structures and in each element of a sequence of them too, so
// {"linear": {"x": 1}} is a whole Twist; a member the type does not have is an
// error rather than ignored.
bool fromJson(const nlohmann::json &json, const DynamicType::_ref_type &type,
              DynamicData::_ref_type &out, std::string &error);

// A sample of `type` with every member at its default, as JSON.
nlohmann::json defaults(const DynamicType::_ref_type &type);

// The value at `path` ("linear.x", "header.frame_id", "position[2]",
// "poses[0].position.x"), or nullptr.
const nlohmann::json *find(const nlohmann::json &json, const std::string &path);
// Sets the value at `path`, making the objects and list elements on the way.
bool assign(nlohmann::json &json, const std::string &path, nlohmann::json value,
            std::string &error);

// A pin's value: a number, flag or text for a scalar, JSON text otherwise.
PhVariant toVariant(const nlohmann::json &value);
nlohmann::json fromVariant(const PhVariant &value);

} // namespace PhDdsJson
