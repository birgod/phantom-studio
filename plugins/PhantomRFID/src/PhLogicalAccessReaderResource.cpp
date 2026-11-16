#include "PhLogicalAccessReaderResource.hpp"

#include <reflection/PhReflection.hpp>

PhLogicalAccessReaderResource::~PhLogicalAccessReaderResource() {
  // The reader thread calls openReader() and the handle: this type's code.
  stopDriver();
}

std::string PhLogicalAccessReaderResource::getReader() const {
  std::lock_guard<std::mutex> lock(_mutex);
  return _reader;
}

void PhLogicalAccessReaderResource::setReader(const std::string &id) {
  {
    std::lock_guard<std::mutex> lock(_mutex);
    if (_reader == id)
      return;
    _reader = id;
  }
  restartDriver();
  notifyPropertyChanged("reader");
}

std::string PhLogicalAccessReaderResource::getReaderListStr() const {
  std::vector<PhRfidReaderInfo> readers;
  {
    std::lock_guard<std::mutex> lock(_finderMutex);
    readers = _finder.listReaders();
  }
  std::string list;
  for (const PhRfidReaderInfo &info : readers) {
    if (!list.empty())
      list += '\n';
    list += info.id + "\t" + info.name;
  }
  return list;
}

std::unique_ptr<PhRfidReader> PhLogicalAccessReaderResource::openReader() {
  std::string id = getReader();
  std::lock_guard<std::mutex> lock(_finderMutex);
  if (id.empty()) {
    const auto readers = _finder.listReaders();
    if (readers.empty())
      return nullptr;
    id = readers.front().id;
  }
  return _finder.openReader(id);
}

PH_REGISTRATION {
  PhType<PhLogicalAccessReaderResource>("LogicalAccessReaderResource")
      .module("RFID")
      .constructor<>()
      .base_class<PhRfidReaderResource>()
      .type_meta(PhMeta::Category, "Device")
      .method("getReaderListStr",
              &PhLogicalAccessReaderResource::getReaderListStr)
      .property("reader", &PhLogicalAccessReaderResource::getReader,
                &PhLogicalAccessReaderResource::setReader)
      .meta("options_method", "getReaderListStr")
      .meta(PhMeta::Description,
            "Which reader, as <backend>/<name>. Empty takes the first one "
            "found.");
}
