#include "PhLogicalAccessProvider.hpp"

#include <core/PhLog.hpp>
#include "PhLogicalAccessReader.hpp"

#include <logicalaccess/dynlibrary/librarymanager.hpp>
#include <logicalaccess/readerproviders/readerprovider.hpp>
#include <logicalaccess/readerproviders/readerunit.hpp>

namespace lla = logicalaccess;

namespace {

// A reader is addressed as "<backend>/<reader name>" -- PC/SC reader names
// carry spaces and punctuation but no slash, and the backend is needed to reach
// the right LLA provider when opening.
constexpr char kSeparator = '/';

std::pair<std::string, std::string> splitLocalId(const std::string &id) {
  const size_t slash = id.find(kSeparator);
  if (slash == std::string::npos)
    return {};
  return {id.substr(0, slash), id.substr(slash + 1)};
}

} // namespace

std::string PhLogicalAccessProvider::name() const { return kName; }

std::vector<PhRfidReaderInfo> PhLogicalAccessProvider::listReaders() const {
  std::vector<PhRfidReaderInfo> readers;
  lla::LibraryManager *manager = lla::LibraryManager::getInstance();
  if (!manager)
    return readers;

  for (const std::string &backend : manager->getAvailableReaders()) {
    try {
      std::shared_ptr<lla::ReaderProvider> provider =
          manager->getReaderProvider(backend);
      if (!provider)
        continue;
      provider->refreshReaderList();
      for (const std::shared_ptr<lla::ReaderUnit> &unit :
           provider->getReaderList()) {
        if (!unit)
          continue;
        PhRfidReaderInfo info;
        info.id = backend + kSeparator + unit->getName();
        info.name = unit->getName();
        readers.push_back(std::move(info));
      }
    } catch (const std::exception &error) {
      // One backend that cannot enumerate must not hide the others: a serial
      // protocol with no port configured throws where PC/SC simply lists.
      PH_LOG_DEBUG("logicalaccess: backend '{}' did not enumerate: {}", backend,
                   error.what());
    } catch (...) {
    }
  }
  return readers;
}

std::unique_ptr<PhRfidReader>
PhLogicalAccessProvider::openReader(const std::string &id) {
  const auto [backend, readerName] = splitLocalId(id);
  if (backend.empty())
    return nullptr;

  lla::LibraryManager *manager = lla::LibraryManager::getInstance();
  if (!manager)
    return nullptr;

  try {
    std::shared_ptr<lla::ReaderProvider> provider =
        manager->getReaderProvider(backend);
    if (!provider)
      return nullptr;
    provider->refreshReaderList();
    for (const std::shared_ptr<lla::ReaderUnit> &unit :
         provider->getReaderList()) {
      if (!unit || unit->getName() != readerName)
        continue;
      auto reader = std::make_unique<PhLogicalAccessReader>(provider, unit);
      if (!reader->open())
        return nullptr;
      return reader;
    }
  } catch (const std::exception &error) {
    PH_LOG_WARN("logicalaccess: cannot open '{}': {}", id, error.what());
  } catch (...) {
  }
  return nullptr;
}
