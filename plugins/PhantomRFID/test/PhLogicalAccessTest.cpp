#include <device/rfid/PhRfidAccess.hpp>
#include <reflection/PhTypeChain.hpp>
#include <reflection/PhTypeInfo.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include "PhLogicalAccessProvider.hpp"
#include "PhLogicalAccessReaderResource.hpp"

#include <algorithm>
#include <chrono>
#include <filesystem>
#include <sstream>
#include <string>
#include <thread>

#include <gtest/gtest.h>
#include <logicalaccess/dynlibrary/librarymanager.hpp>
#include <logicalaccess/plugins/llacommon/settings.hpp>
#if defined(_WIN32)
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

// What can be checked without a reader plugged in.
//
// The one that matters is the first: liblogicalaccess dlopens its reader
// backends from a folder list of its own, and on Linux the default entry is the
// process's working directory. Nothing fails when that is wrong -- the machine
// simply reports that it has no readers -- so the fact under test is that the
// backends we bundled are the ones it finds.
namespace {

class PhLogicalAccessTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    // What PhRfidPlugin::initialize() does from the bundle path the
    // plugin server hands it; here the path comes from the build.
    auto *settings = logicalaccess::Settings::getInstance();
    settings->PluginFolders.insert(settings->PluginFolders.begin(),
                                   PH_LLA_BACKEND_DIR);
#if defined(_WIN32)
    // ⚠️ And what PhPluginServer does on loading the bundle, which this test
    // never does: LLA opens a backend with a plain LoadLibrary, and Windows
    // looks for that DLL's dependencies -- pcscreaders.dll needs
    // iso7816readers.dll and a dozen other siblings -- not in its folder but
    // in the process's search directories.
    SetDefaultDllDirectories(LOAD_LIBRARY_SEARCH_DEFAULT_DIRS);
    const auto backends = std::filesystem::path(PH_LLA_BACKEND_DIR)
                              .lexically_normal()
                              .make_preferred();
    ASSERT_NE(AddDllDirectory(backends.c_str()), nullptr)
        << backends << ": error " << GetLastError();
#endif
  }
};

} // namespace

TEST_F(PhLogicalAccessTest, TheBundledBackendsAreTheOnesItFinds) {
  const std::vector<std::string> backends =
      logicalaccess::LibraryManager::getInstance()->getAvailableReaders();

  // PC/SC is the backend LLA is here for; if the folder were wrong this
  // list would be empty and every other test here would still pass.
  EXPECT_NE(std::find(backends.begin(), backends.end(), "PCSC"), backends.end())
      << "liblogicalaccess found no PC/SC backend in " << PH_LLA_BACKEND_DIR;
}

TEST_F(PhLogicalAccessTest, EnumeratingIsSafeWithNoReaderAttached) {
  PhLogicalAccessProvider provider;
  EXPECT_EQ(provider.name(), std::string("logicalaccess"));

  // May legitimately be empty. What must not happen is an exception crossing
  // out of the provider: LLA reports failure by throwing, and the engine's
  // contract is a value.
  std::vector<PhRfidReaderInfo> readers;
  ASSERT_NO_THROW(readers = provider.listReaders());
  for (const PhRfidReaderInfo &reader : readers) {
    EXPECT_NE(reader.id.find('/'), std::string::npos) << reader.id;
    EXPECT_FALSE(reader.name.empty());
  }
}

TEST_F(PhLogicalAccessTest, OpeningSomethingThatIsNotThereYieldsNothing) {
  PhLogicalAccessProvider provider;
  EXPECT_EQ(provider.openReader("PCSC/no such reader"), nullptr);
  EXPECT_EQ(provider.openReader("NoSuchBackend/whatever"), nullptr);
  EXPECT_EQ(provider.openReader("unqualified"), nullptr); // no backend prefix
}

// ⚠️ The unit keeps only a weak_ptr to its LLA provider, and every
// LibraryManager::getReaderProvider() call builds a new one. If the reader does
// not hold it, it dies when openReader() returns and the first poll
// dereferences the expired provider. The fault only shows once a reader is
// attached and opened, so this skips on machines without one.
TEST_F(PhLogicalAccessTest, AnOpenedReaderOutlivesTheProviderLookup) {
  PhLogicalAccessProvider provider;
  const std::vector<PhRfidReaderInfo> readers = provider.listReaders();
  if (readers.empty())
    GTEST_SKIP() << "no reader attached";

  std::unique_ptr<PhRfidReader> reader = provider.openReader(readers[0].id);
  ASSERT_NE(reader, nullptr) << readers[0].id;
  PhRfidTag tag;
  for (int i = 0; i < 3; ++i)
    reader->waitInsertion(std::chrono::milliseconds(10), tag);
}

TEST_F(PhLogicalAccessTest, TheDeviceIsAnRfidReaderAsset) {
  PhLogicalAccessReaderResource device;
  // An RFID reader device like any other: a Tag sensor and RFID access.
  EXPECT_TRUE(device.find<PhTagSensor>());
  EXPECT_TRUE(device.findService<PhRfidAccess>());

  // The dropdown lists what the finder lists, as "id\tname".
  std::string list;
  ASSERT_NO_THROW(list = device.getReaderListStr());
  std::istringstream lines(list);
  for (std::string line; std::getline(lines, line);)
    EXPECT_NE(line.find('\t'), std::string::npos) << line;

  PhTypeInfo *type =
      PhTypeRegistry::getTypeByName("LogicalAccessReaderResource");
  ASSERT_NE(type, nullptr);
  EXPECT_EQ(type->getConstructorCount(), 1u);
  EXPECT_TRUE(PhTypeChain::derivesFrom("LogicalAccessReaderResource",
                                       "RfidReaderResource"));
}

TEST_F(PhLogicalAccessTest, AReaderThatIsNotThereIsWaitedFor) {
  PhLogicalAccessReaderResource device;
  device.setReader("PCSC/no such reader");
  device.enable();
  std::this_thread::sleep_for(std::chrono::milliseconds(300));
  EXPECT_FALSE(device.isStreaming()); // retrying, not crashed
  device.disable();
}