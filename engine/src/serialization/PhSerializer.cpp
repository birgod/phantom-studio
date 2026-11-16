#include "serialization/PhSerializer.hpp"

#include "os/PhFile.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "serialization/PhArchive.hpp"
#include "serialization/PhArchiveFile.hpp"
#include "serialization/PhReflectionArchive.hpp"

namespace {

PhArchive::Format toArchiveFormat(PhSerializer::Format format) {
  switch (format) {
  case PhSerializer::Format::JSON:
    return PhArchive::Format::JSON;
  case PhSerializer::Format::YAML:
    return PhArchive::Format::YAML;
  case PhSerializer::Format::XML:
    return PhArchive::Format::XML;
  default:
    return PhArchive::Format::TOML;
  }
}

} // namespace

PhSerializer::Format PhSerializer::inferFormat(const std::string &path) {
  switch (PhArchive::inferFormat(path)) {
  case PhArchive::Format::JSON:
    return Format::JSON;
  case PhArchive::Format::YAML:
    return Format::YAML;
  case PhArchive::Format::XML:
    return Format::XML;
  default:
    return Format::TOML;
  }
}

std::string PhSerializer::serializeToString(void *obj, PhTypeInfo *typeInfo,
                                            Format format) {
  return PhReflectionArchive::save(obj, typeInfo).dump(toArchiveFormat(format));
}

bool PhSerializer::saveToFile(void *obj, PhTypeInfo *typeInfo,
                              const std::string &path, Format format) {
  return PhArchiveFile::write(path, PhReflectionArchive::save(obj, typeInfo),
                              toArchiveFormat(format));
}

bool PhSerializer::deserializeFromString(void *obj, PhTypeInfo *typeInfo,
                                         const std::string &data,
                                         Format format) {
  bool ok = false;
  PhArchive node = PhArchive::parse(data, toArchiveFormat(format), &ok);
  if (!ok)
    return false;
  return PhReflectionArchive::load(obj, typeInfo, node);
}

bool PhSerializer::loadFromFile(void *obj, PhTypeInfo *typeInfo,
                                const std::string &path, Format format) {
  const std::optional<PhArchive> node =
      PhArchiveFile::read(path, toArchiveFormat(format));
  return node && PhReflectionArchive::load(obj, typeInfo, *node);
}
