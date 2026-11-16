#pragma once

#include "PhRosBackend.hpp"

#include <memory>
#include <string>

#include <rclcpp/serialization.hpp>
#include <rclcpp/serialized_message.hpp>
#include <rcpputils/shared_library.hpp>
#include <rosidl_typesupport_introspection_cpp/message_introspection.hpp>

// One message type, known by name only ("geometry_msgs/msg/Twist"): its
// typesupport libraries loaded from the installation, and the way between a
// serialized message and the values in it. What lets a topic of any type be
// read and written without code compiled for it.
//
// The values are read and written through the C++ introspection typesupport
// -- each field's name, type and offset, and accessors for its sequences --
// and (de)serialized with the C++ typesupport, the same one a compiled node
// would use.
class PhRosMessageType {
public:
  // Null with `error` when the type is not installed.
  static std::shared_ptr<const PhRosMessageType> load(const std::string &type,
                                                      std::string &error);

  const std::string &name() const { return _name; }

  // A fresh message of this type: every field at its default.
  PhRosValue defaults() const;
  // The values in a serialized message. False with `error` when it does not
  // deserialize as this type.
  bool read(const rclcpp::SerializedMessage &message, PhRosValue &out,
            std::string &error) const;
  // A serialized message from values: fields left out keep their defaults,
  // numbers convert to the field's type, a field of the wrong kind fails.
  bool write(const PhRosValue &value, rclcpp::SerializedMessage &out,
             std::string &error) const;

private:
  PhRosMessageType() = default;

  std::string _name;
  std::shared_ptr<rcpputils::SharedLibrary> _introspectionLibrary;
  std::shared_ptr<rcpputils::SharedLibrary> _cppLibrary;
  const rosidl_typesupport_introspection_cpp::MessageMembers *_members =
      nullptr;
  std::unique_ptr<rclcpp::SerializationBase> _serialization;
};
