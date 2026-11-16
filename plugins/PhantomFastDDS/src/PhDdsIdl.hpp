#pragma once

#include <string>
#include <vector>

#include <fastdds/dds/xtypes/dynamic_types/DynamicType.hpp>

// Types from an IDL file.
namespace PhDdsIdl {

// Every structure `path` defines, in the order it does. Its #includes are
// read here rather than by a C preprocessor (which Fast DDS would run, and a
// machine without a compiler does not have): a name is looked for beside the
// including file, then in the directories above the file named, so a ROS
// share/ tree ("builtin_interfaces/msg/Time.idl") resolves as it lies.
bool load(const std::string &path,
          std::vector<eprosima::fastdds::dds::DynamicType::_ref_type> &types,
          std::string &error);

// The text Fast DDS is given for `path`: its includes put in place, each
// file once.
bool expand(const std::string &path, std::string &text, std::string &error);

} // namespace PhDdsIdl
