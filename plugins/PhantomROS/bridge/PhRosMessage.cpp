#include "PhRosMessage.hpp"
#include <algorithm>
#include <cstddef>
#include <cstdlib>
#include <new>
#include <rclcpp/typesupport_helpers.hpp>
#include <rosidl_runtime_c/message_type_support_struct.h>
#include <rosidl_typesupport_introspection_cpp/field_types.hpp>
#include <rosidl_typesupport_introspection_cpp/message_introspection.hpp>
#include <type_traits>

namespace ti = rosidl_typesupport_introspection_cpp;

namespace {

constexpr const char *kIntrospection = "rosidl_typesupport_introspection_cpp";
constexpr const char *kCpp = "rosidl_typesupport_cpp";
constexpr std::align_val_t kAlignment{alignof(std::max_align_t)};

// A message's memory, made and unmade the way its type says.
class Instance {
public:
  explicit Instance(const ti::MessageMembers *members) : _members(members) {
    _data = ::operator new(members->size_of_, kAlignment);
    members->init_function(_data,
                           rosidl_runtime_cpp::MessageInitialization::ALL);
  }
  ~Instance() {
    _members->fini_function(_data);
    ::operator delete(_data, kAlignment);
  }
  Instance(const Instance &) = delete;
  Instance &operator=(const Instance &) = delete;

  void *data() { return _data; }

private:
  const ti::MessageMembers *_members;
  void *_data = nullptr;
};

// The members of a field that is itself a message.
const ti::MessageMembers *nested(const ti::MessageMember &member) {
  if (member.type_id_ != ti::ROS_TYPE_MESSAGE || !member.members_)
    return nullptr;
  const rosidl_message_type_support_t *support =
      get_message_typesupport_handle(member.members_, kIntrospection);
  return support ? static_cast<const ti::MessageMembers *>(support->data)
                 : nullptr;
}

// Calls `f` with a value of the C++ type a field type id stands for, the
// types rosidl_generator_cpp maps them to. False for a message (or a type
// id this does not know).
template <typename F> bool dispatch(uint8_t type, F &&f) {
  switch (type) {
  case ti::ROS_TYPE_FLOAT:
    f(float{});
    return true;
  case ti::ROS_TYPE_DOUBLE:
    f(double{});
    return true;
  case ti::ROS_TYPE_LONG_DOUBLE:
    f(static_cast<long double>(0));
    return true;
  case ti::ROS_TYPE_CHAR:
  case ti::ROS_TYPE_OCTET:
    f(static_cast<unsigned char>(0));
    return true;
  case ti::ROS_TYPE_WCHAR:
    f(char16_t{});
    return true;
  case ti::ROS_TYPE_BOOLEAN:
    f(bool{});
    return true;
  case ti::ROS_TYPE_UINT8:
    f(uint8_t{});
    return true;
  case ti::ROS_TYPE_INT8:
    f(int8_t{});
    return true;
  case ti::ROS_TYPE_UINT16:
    f(uint16_t{});
    return true;
  case ti::ROS_TYPE_INT16:
    f(int16_t{});
    return true;
  case ti::ROS_TYPE_UINT32:
    f(uint32_t{});
    return true;
  case ti::ROS_TYPE_INT32:
    f(int32_t{});
    return true;
  case ti::ROS_TYPE_UINT64:
    f(uint64_t{});
    return true;
  case ti::ROS_TYPE_INT64:
    f(int64_t{});
    return true;
  case ti::ROS_TYPE_STRING:
    f(std::string{});
    return true;
  case ti::ROS_TYPE_WSTRING:
    f(std::u16string{});
    return true;
  default:
    return false;
  }
}

std::string toUtf8(const std::u16string &text) {
  std::string out;
  for (size_t i = 0; i < text.size(); ++i) {
    uint32_t c = text[i];
    if (c >= 0xD800 && c < 0xDC00 && i + 1 < text.size()) {
      c = 0x10000 + ((c - 0xD800) << 10) + (text[++i] - 0xDC00);
    }
    if (c < 0x80) {
      out += static_cast<char>(c);
    } else if (c < 0x800) {
      out += static_cast<char>(0xC0 | (c >> 6));
      out += static_cast<char>(0x80 | (c & 0x3F));
    } else if (c < 0x10000) {
      out += static_cast<char>(0xE0 | (c >> 12));
      out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (c & 0x3F));
    } else {
      out += static_cast<char>(0xF0 | (c >> 18));
      out += static_cast<char>(0x80 | ((c >> 12) & 0x3F));
      out += static_cast<char>(0x80 | ((c >> 6) & 0x3F));
      out += static_cast<char>(0x80 | (c & 0x3F));
    }
  }
  return out;
}

std::u16string toUtf16(const std::string &text) {
  std::u16string out;
  for (size_t i = 0; i < text.size();) {
    const auto b = static_cast<unsigned char>(text[i]);
    uint32_t c = b;
    size_t extra = b >= 0xF0 ? 3 : b >= 0xE0 ? 2 : b >= 0xC0 ? 1 : 0;
    if (extra)
      c = b & (0x3F >> extra);
    for (size_t k = 1; k <= extra && i + k < text.size(); ++k)
      c = (c << 6) | (static_cast<unsigned char>(text[i + k]) & 0x3F);
    i += extra + 1;
    if (c >= 0x10000) {
      c -= 0x10000;
      out += static_cast<char16_t>(0xD800 + (c >> 10));
      out += static_cast<char16_t>(0xDC00 + (c & 0x3FF));
    } else {
      out += static_cast<char16_t>(c);
    }
  }
  return out;
}

template <typename T> PhRosValue toValue(const T &v) {
  if constexpr (std::is_same_v<T, bool>)
    return PhRosValue::ofBool(v);
  else if constexpr (std::is_floating_point_v<T>)
    return PhRosValue::ofFloat(static_cast<double>(v));
  else if constexpr (std::is_same_v<T, std::string>)
    return PhRosValue::ofString(v);
  else if constexpr (std::is_same_v<T, std::u16string>)
    return PhRosValue::ofString(toUtf8(v));
  else if constexpr (std::is_signed_v<T>)
    return PhRosValue::ofInt(static_cast<int64_t>(v));
  else
    return PhRosValue::ofUInt(static_cast<uint64_t>(v));
}

// A value into a field of type T. Null leaves the field as it is; numbers
// convert between each other (and from text that reads as one); text goes
// only into text.
template <typename T>
bool fromValue(const PhRosValue &v, T &out, const std::string &path,
               std::string &error) {
  if (v.kind == PhRosValue::Kind::Null)
    return true;
  if constexpr (std::is_same_v<T, std::string> ||
                std::is_same_v<T, std::u16string>) {
    if (v.kind != PhRosValue::Kind::String) {
      error = path + ": expected text";
      return false;
    }
    if constexpr (std::is_same_v<T, std::string>)
      out = v.text;
    else
      out = toUtf16(v.text);
    return true;
  } else {
    double number = 0.0;
    if (v.kind == PhRosValue::Kind::String) {
      if (v.text == "true" || v.text == "false") {
        number = v.text == "true" ? 1.0 : 0.0;
      } else {
        char *end = nullptr;
        number = std::strtod(v.text.c_str(), &end);
        if (v.text.empty() || *end != '\0') {
          error = path + ": expected a number, not \"" + v.text + "\"";
          return false;
        }
      }
    } else if (v.isNumber()) {
      // Whole numbers straight across, so a 64-bit one keeps every digit.
      if constexpr (std::is_integral_v<T> && !std::is_same_v<T, bool>) {
        if (v.kind == PhRosValue::Kind::Int) {
          out = static_cast<T>(v.integer);
          return true;
        }
        if (v.kind == PhRosValue::Kind::UInt) {
          out = static_cast<T>(v.unsignedInteger);
          return true;
        }
      }
      number = v.asDouble();
    } else {
      error = path + ": expected a number";
      return false;
    }
    if constexpr (std::is_same_v<T, bool>)
      out = number != 0.0;
    else
      out = static_cast<T>(number);
    return true;
  }
}

PhRosValue readMessage(const ti::MessageMembers *members, const void *message);

PhRosValue readMember(const ti::MessageMember &member, const void *field) {
  const ti::MessageMembers *sub = nested(member);
  if (!member.is_array_) {
    if (sub)
      return readMessage(sub, field);
    PhRosValue out;
    dispatch(member.type_id_, [&](auto zero) {
      using T = decltype(zero);
      out = toValue(*static_cast<const T *>(field));
    });
    return out;
  }
  PhRosValue items = PhRosValue::array();
  const size_t count = member.size_function(field);
  items.items.reserve(count);
  for (size_t i = 0; i < count; ++i) {
    if (sub) {
      items.items.push_back(
          readMessage(sub, member.get_const_function(field, i)));
      continue;
    }
    dispatch(member.type_id_, [&](auto zero) {
      using T = decltype(zero);
      T value{};
      member.fetch_function(field, i, &value);
      items.items.push_back(toValue(value));
    });
  }
  return items;
}

PhRosValue readMessage(const ti::MessageMembers *members,
                       const void *message) {
  PhRosValue object = PhRosValue::object();
  object.fields.reserve(members->member_count_);
  for (uint32_t i = 0; i < members->member_count_; ++i) {
    const ti::MessageMember &member = members->members_[i];
    const void *field = static_cast<const uint8_t *>(message) + member.offset_;
    object.fields.emplace_back(member.name_, readMember(member, field));
  }
  return object;
}

bool writeMessage(const ti::MessageMembers *members, void *message,
                  const PhRosValue &value, const std::string &path,
                  std::string &error);

bool writeMember(const ti::MessageMember &member, void *field,
                 const PhRosValue &value, const std::string &path,
                 std::string &error) {
  const ti::MessageMembers *sub = nested(member);
  if (!member.is_array_) {
    if (sub)
      return writeMessage(sub, field, value, path + ".", error);
    bool ok = true;
    dispatch(member.type_id_, [&](auto zero) {
      using T = decltype(zero);
      ok = fromValue(value, *static_cast<T *>(field), path, error);
    });
    return ok;
  }
  if (value.kind == PhRosValue::Kind::Null)
    return true;
  if (value.kind != PhRosValue::Kind::Array) {
    error = path + ": expected an array";
    return false;
  }
  size_t count = value.items.size();
  if (member.resize_function) {
    if (member.is_upper_bound_ && count > member.array_size_) {
      error = path + ": at most " + std::to_string(member.array_size_) +
              " items";
      return false;
    }
    member.resize_function(field, count);
  } else {
    // A fixed array: what is given fills it from the front.
    count = std::min(count, member.array_size_);
  }
  for (size_t i = 0; i < count; ++i) {
    const std::string at = path + "[" + std::to_string(i) + "]";
    if (sub) {
      if (!writeMessage(sub, member.get_function(field, i), value.items[i],
                        at + ".", error))
        return false;
      continue;
    }
    bool ok = true;
    dispatch(member.type_id_, [&](auto zero) {
      using T = decltype(zero);
      T item{};
      ok = fromValue(value.items[i], item, at, error);
      if (ok)
        member.assign_function(field, i, &item);
    });
    if (!ok)
      return false;
  }
  return true;
}

bool writeMessage(const ti::MessageMembers *members, void *message,
                  const PhRosValue &value, const std::string &path,
                  std::string &error) {
  if (value.kind == PhRosValue::Kind::Null)
    return true;
  if (value.kind != PhRosValue::Kind::Object) {
    error = (path.empty() ? std::string("message") : path) +
            ": expected an object";
    return false;
  }
  for (const auto &[name, fieldValue] : value.fields) {
    const ti::MessageMember *member = nullptr;
    for (uint32_t i = 0; i < members->member_count_; ++i)
      if (name == members->members_[i].name_)
        member = &members->members_[i];
    if (!member) {
      error = path + name + ": no such field in " +
              members->message_namespace_ + "::" + members->message_name_;
      return false;
    }
    void *field = static_cast<uint8_t *>(message) + member->offset_;
    if (!writeMember(*member, field, fieldValue, path + name, error))
      return false;
  }
  return true;
}

} // namespace

std::shared_ptr<const PhRosMessageType>
PhRosMessageType::load(const std::string &type, std::string &error) {
  auto loaded = std::shared_ptr<PhRosMessageType>(new PhRosMessageType());
  loaded->_name = type;
  try {
    loaded->_introspectionLibrary =
        rclcpp::get_typesupport_library(type, kIntrospection);
    const rosidl_message_type_support_t *introspection =
        rclcpp::get_message_typesupport_handle(type, kIntrospection,
                                               *loaded->_introspectionLibrary);
    loaded->_members =
        static_cast<const ti::MessageMembers *>(introspection->data);
    loaded->_cppLibrary = rclcpp::get_typesupport_library(type, kCpp);
    const rosidl_message_type_support_t *cpp =
        rclcpp::get_message_typesupport_handle(type, kCpp,
                                               *loaded->_cppLibrary);
    loaded->_serialization = std::make_unique<rclcpp::SerializationBase>(cpp);
  } catch (const std::exception &e) {
    error = "cannot load the message type '" + type + "': " + e.what();
    return nullptr;
  }
  return loaded;
}

PhRosValue PhRosMessageType::defaults() const {
  Instance message(_members);
  return readMessage(_members, message.data());
}

bool PhRosMessageType::read(const rclcpp::SerializedMessage &message,
                            PhRosValue &out, std::string &error) const {
  Instance instance(_members);
  try {
    _serialization->deserialize_message(&message, instance.data());
  } catch (const std::exception &e) {
    error = "not a " + _name + ": " + e.what();
    return false;
  }
  out = readMessage(_members, instance.data());
  return true;
}

bool PhRosMessageType::write(const PhRosValue &value,
                             rclcpp::SerializedMessage &out,
                             std::string &error) const {
  Instance instance(_members);
  if (!writeMessage(_members, instance.data(), value, "", error))
    return false;
  try {
    _serialization->serialize_message(instance.data(), &out);
  } catch (const std::exception &e) {
    error = "cannot serialize a " + _name + ": " + e.what();
    return false;
  }
  return true;
}
