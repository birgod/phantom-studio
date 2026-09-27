#include "PhLogicalAccessProvider.hpp"
#include <PhRfidServer.hpp>
#include <algorithm>
#include <chrono>
#include <gtest/gtest.h>
#include <logicalaccess/dynlibrary/librarymanager.hpp>
#include <logicalaccess/plugins/llacommon/settings.hpp>
#include <string>

// What can be checked without a reader plugged in.
//
// The one that matters is the first: liblogicalaccess dlopens its reader
// backends from a folder list of its own, and on Linux the default entry is the
// process's working directory. Nothing fails when that is wrong -- the machine
// simply reports that it has no readers -- so the fact under test is that the
// backends we bundled are the ones it finds.
namespace {

class PhantomLogicalAccessTest : public ::testing::Test {
protected:
  static void SetUpTestSuite() {
    // What PhLogicalAccessPlugin::initialize() does from the bundle path the
    // plugin server hands it; here the path comes from the build.
    auto *settings = logicalaccess::Settings::getInstance();
    settings->PluginFolders.insert(settings->PluginFolders.begin(),
                                   PH_LLA_BACKEND_DIR);
  }
};

} // namespace

TEST_F(PhantomLogicalAccessTest, TheBundledBackendsAreTheOnesItFinds) {
  const std::vector<std::string> backends =
      logicalaccess::LibraryManager::getInstance()->getAvailableReaders();

  // PC/SC is the backend this plugin exists for; if the folder were wrong this
  // list would be empty and every other test here would still pass.
  EXPECT_NE(std::find(backends.begin(), backends.end(), "PCSC"), backends.end())
      << "liblogicalaccess found no PC/SC backend in " << PH_LLA_BACKEND_DIR;
}

TEST_F(PhantomLogicalAccessTest, EnumeratingIsSafeWithNoReaderAttached) {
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

TEST_F(PhantomLogicalAccessTest, OpeningSomethingThatIsNotThereYieldsNothing) {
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
TEST_F(PhantomLogicalAccessTest, AnOpenedReaderOutlivesTheProviderLookup) {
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

TEST_F(PhantomLogicalAccessTest, TheServerTakesTheProviderAndGivesItBack) {
  PhRfidServer server;
  ASSERT_TRUE(server.initialize());

  server.registerProvider(std::make_shared<PhLogicalAccessProvider>());
  EXPECT_TRUE(server.hasProvider(PhLogicalAccessProvider::kName));
  for (const PhRfidReaderInfo &reader : server.listReaders()) {
    if (reader.provider != PhLogicalAccessProvider::kName)
      continue;
    // The server qualifies the provider's local id, and only the server does.
    EXPECT_EQ(reader.id.rfind("logicalaccess:", 0), 0u);
  }

  // What the plugin does before it is unmapped.
  server.unregisterProvider(PhLogicalAccessProvider::kName);
  EXPECT_FALSE(server.hasProvider(PhLogicalAccessProvider::kName));

  server.finalize();
}
