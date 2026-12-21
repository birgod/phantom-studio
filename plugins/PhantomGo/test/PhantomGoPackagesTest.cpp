#include <network/PhHttpServer.hpp>
#include <reflection/PhTypeRegistry.hpp>
#include <scripting/PhScriptPackageServer.hpp>
#include <settings/PhCredentialSettings.hpp>
#include <settings/PhSettingsServer.hpp>
#include "PhGoProject.hpp"
#include "PhGoTestProject.hpp"

#include <array>
#include <atomic>
#include <chrono>
#include <cstdint>
#include <cstdlib>
#include <iterator>
#include <map>
#include <thread>
#include <vector>

#include "../../../engine/test/network/PhTestCertificates.hpp"

namespace fs = std::filesystem;

namespace {

std::string readAll(const fs::path &path) {
  std::ifstream in(path, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}

void writeFile(const fs::path &path, const std::string &text) {
  fs::create_directories(path.parent_path());
  std::ofstream(path, std::ios::binary) << text;
}

void setVariable(const char *name, const std::string &value) {
#ifdef _WIN32
  _putenv_s(name, value.c_str());
#else
  setenv(name, value.c_str(), 1);
#endif
}

// A zip of files that are not compressed: what a module proxy serves.
std::string zipOf(const std::map<std::string, std::string> &files) {
  const auto number = [](uint32_t value, int bytes) {
    std::string out;
    for (int i = 0; i < bytes; ++i)
      out += static_cast<char>(value >> (8 * i));
    return out;
  };
  const auto crcOf = [](const std::string &data) {
    uint32_t crc = ~0u;
    for (const unsigned char c : data) {
      crc ^= c;
      for (int bit = 0; bit < 8; ++bit)
        crc = (crc >> 1) ^ (crc & 1 ? 0xEDB88320u : 0u);
    }
    return ~crc;
  };
  std::string out, directory;
  for (const auto &[name, data] : files) {
    const std::string size = number(static_cast<uint32_t>(data.size()), 4);
    // Version, flags, method, time, date, CRC, both sizes, name, extra.
    const std::string common =
        number(20, 2) + number(0, 4) + number(0, 2) + number(0x21, 2) +
        number(crcOf(data), 4) + size + size +
        number(static_cast<uint32_t>(name.size()), 2) + number(0, 2);
    directory += number(0x02014b50, 4) + number(20, 2) + common + number(0, 4) +
                 number(0, 2) + number(0, 4) +
                 number(static_cast<uint32_t>(out.size()), 4) + name;
    out += number(0x04034b50, 4) + common + name + data;
  }
  const std::string count = number(static_cast<uint32_t>(files.size()), 2);
  return out + directory + number(0x06054b50, 4) + number(0, 4) + count +
         count + number(static_cast<uint32_t>(directory.size()), 4) +
         number(static_cast<uint32_t>(out.size()), 4) + number(0, 2);
}

} // namespace

class PhantomGoPackagesTest : public PhGoTestProject {
protected:
  void SetUp() override {
    PhGoTestProject::SetUp();
    // Not the user's cache.
    setVariable("GOMODCACHE", (folder / "cache").string());
    packages = PhEngine::instance().findSubsystem<PhScriptPackageServer>();
    ASSERT_NE(packages, nullptr);
  }

  void TearDown() override {
    // go leaves its cache so that nobody writes to it.
    std::error_code ec;
    for (const auto &entry :
         fs::recursive_directory_iterator(folder / "cache", ec))
      if (entry.is_directory())
        fs::permissions(entry.path(), fs::perms::owner_all,
                        fs::perm_options::add, ec);
    PhGoTestProject::TearDown();
  }

  template <typename T> void set(const char *property, std::vector<T> values) {
    ASSERT_TRUE(PhEngine::instance().getSubsystem<PhSettingsServer>().setValue(
        PhTypeRegistry::findType("GoPackageSettings"), property,
        PhVariant(std::make_shared<std::vector<T>>(std::move(values)))));
  }

  PhScriptPackageStatus settled() {
    const auto deadline =
        std::chrono::steady_clock::now() + std::chrono::minutes(2);
    while (packages->busy() && std::chrono::steady_clock::now() < deadline)
      std::this_thread::sleep_for(std::chrono::milliseconds(20));
    return packages->status("go");
  }

  // What the one property of a script that imports `path` starts as.
  PhScriptModuleResult loadUsing(const std::string &path) {
    return load("uses", "package scripts\n\nimport (\n\t\"phantom/engine\"\n\n"
                        "\tused \"" +
                            path + R"("
)

type Uses struct {
	engine.Component3d
	Value float64 `ph:"export"`
}

func NewUses() *Uses { return &Uses{Value: used.Value()} }
)");
  }

  PhScriptPackageServer *packages = nullptr;
};

// A folder of the project is a module too, so nothing here asks the network.
TEST_F(PhantomGoPackagesTest, AProjectsModuleReachesItsScripts) {
  writeFile(folder / "modules" / "my probe" / "go.mod",
            "module example.com/probe\n\ngo 1.24\n");
  writeFile(folder / "modules" / "my probe" / "probe.go",
            "package probe\n\nfunc Value() float64 { return 42 }\n");
  set<PhScriptPackage>("packages", {{.name = "example.com/probe",
                                     .source = "modules/my probe"}});
  const PhScriptPackageStatus status = settled();
  ASSERT_EQ(status.state, PhScriptPackageState::Ready)
      << status.diagnostic.message << "\n"
      << status.output;
  ASSERT_EQ(status.locked.size(), 1u);
  EXPECT_EQ(status.locked[0].name, "example.com/probe");

  PhScriptModuleResult built = loadUsing("example.com/probe");
  ASSERT_TRUE(built.success) << built.diagnostic;
  EXPECT_DOUBLE_EQ(
      built.classes.at(0).findProperty("value")->defaultValue.toDouble(), 42);

  // Its files are what is built from, so the library is out of date.
  const PhGoProject project(PH_GO, folder.string(), PH_GO_RUNTIME_DIR);
  EXPECT_TRUE(project.isUpToDate());
  writeFile(folder / "modules" / "my probe" / "probe.go",
            "package probe\n\nfunc Value() float64 { return 43 }\n");
  EXPECT_FALSE(project.isUpToDate());

  // Off the list, a build has it no more, and says which.
  ASSERT_TRUE(packages->remove("go", "example.com/probe"));
  EXPECT_EQ(settled().state, PhScriptPackageState::Ready);
  built = loadUsing("example.com/probe");
  EXPECT_FALSE(built.success);
  EXPECT_NE(built.diagnostic.find("example.com/probe"), std::string::npos)
      << built.diagnostic;
}

// A company's proxy: what a module needs in any of its packages comes with it,
// the version stays until it is asked again, and the secret is in nothing that
// is written. go sends one over https only, and takes the test's certificate on
// Linux only; elsewhere the proxy asks for none.
TEST_F(PhantomGoPackagesTest, AModuleComesFromTheProjectsProxy) {
#ifdef __linux__
  const bool secret = true;
  writeFile(folder / "tls.crt", kCertificate);
  writeFile(folder / "tls.key", kPrivateKey);
  setVariable("SSL_CERT_FILE", (folder / "tls.crt").string());
#else
  const bool secret = false;
#endif
  PhHttpServer server;
  std::atomic<int> refused = 0;
  std::string versions = "v1.2.0\n";
  const auto serve = [&](const std::string &path, const std::string &body) {
    server.get(path, [&, body, path](const PhHttpServer::Request &request,
                                     PhHttpServer::Reply &reply) {
      // "ann:s3cret"
      if (secret &&
          request.header("Authorization") != "Basic YW5uOnMzY3JldA==") {
        ++refused;
        reply.set(401, "who are you");
        return;
      }
      reply.set(200, path.ends_with("/a/@v/list") ? versions : body,
                "application/octet-stream");
    });
  };
  const auto publish = [&](const std::string &name, const std::string &version,
                           std::map<std::string, std::string> files) {
    const std::string at = "/" + name + "/@v/";
    const std::string manifest = files["go.mod"];
    std::map<std::string, std::string> zipped;
    for (const auto &[file, text] : files)
      zipped[name + "@" + version + "/" + file] = text;
    serve(at + version + ".info", "{\"Version\":\"" + version + "\"}");
    serve(at + version + ".mod", manifest);
    serve(at + version + ".zip", zipOf(zipped));
  };
  const std::string manifest = "module corp.example/team/a\n\ngo 1.24\n\n"
                               "require corp.example/team/b v0.1.0\n";
  for (const std::string &version : {"v1.2.0", "v1.3.0"})
    publish("corp.example/team/a", version,
            {{"go.mod", manifest},
             {"a.go", "package a\n"},
             {"sub/sub.go", "package sub\n\nimport \"corp.example/team/b\"\n\n"
                            "func Value() float64 { return b.Value() }\n"}});
  serve("/corp.example/team/a/@v/list", "");
  publish("corp.example/team/b", "v0.1.0",
          {{"go.mod", "module corp.example/team/b\n\ngo 1.24\n"},
           {"b.go", "package b\n\nfunc Value() float64 { return 7 }\n"}});
  if (secret) {
    ASSERT_TRUE(server.enableTls((folder / "tls.crt").string(),
                                 (folder / "tls.key").string()));
  }
  ASSERT_TRUE(server.start(PhEndpoint(PhIpAddress::loopback(), 0)));

  set<PhScriptPackageIndex>(
      "indexes", {{.name = "company",
                   .url = std::string(secret ? "https" : "http") +
                          "://127.0.0.1:" + std::to_string(server.port()),
                   .credential = secret ? "company-go" : "",
                   .replacesDefault = true}});
  set<PhScriptPackage>(
      "packages",
      {{.name = "corp.example/team/a", .version = "v1", .source = "company"}});
  PhScriptPackageStatus status = settled();
  if (secret) {
    // No secret on this machine: it says which.
    EXPECT_EQ(status.state, PhScriptPackageState::Failed);
    EXPECT_NE(status.diagnostic.message.find("company-go"), std::string::npos)
        << status.diagnostic.message;
    auto &secrets = PhSettingsServer::section<PhCredentialSettings>()->secrets;
    secrets["company-go"] = "ann:wr0ng";
    packages->sync("go");
    status = settled();
    EXPECT_EQ(status.state, PhScriptPackageState::Failed);
    EXPECT_GE(refused.load(), 1);
    EXPECT_EQ(status.output.find("wr0ng"), std::string::npos) << status.output;
    secrets["company-go"] = "ann:s3cret";
    packages->sync("go");
    status = settled();
  }
  ASSERT_EQ(status.state, PhScriptPackageState::Ready)
      << status.diagnostic.message << "\n"
      << status.output;
  const std::vector<PhScriptPackageVersion> first = {
      {"corp.example/team/a", "v1.2.0"}, {"corp.example/team/b", "v0.1.0"}};
  EXPECT_EQ(status.locked, first);
  EXPECT_EQ(packages->versions("go", "corp.example/team/a"),
            std::vector<std::string>{"v1.2.0"});

  // Of a package nothing imported when it was fetched.
  const PhScriptModuleResult built = loadUsing("corp.example/team/a/sub");
  ASSERT_TRUE(built.success) << built.diagnostic;
  EXPECT_DOUBLE_EQ(
      built.classes.at(0).findProperty("value")->defaultValue.toDouble(), 7);

  // Another machine takes the versions of the lock, newer ones or not.
  versions = "v1.2.0\nv1.3.0\n";
  fs::remove(folder / ".phantom" / "go" / "packages.fetched");
  packages->sync("go");
  EXPECT_EQ(settled().locked, first);
  // So does the list with one more in it.
  writeFile(folder / "modules" / "probe" / "go.mod",
            "module example.com/probe\n\ngo 1.24\n");
  writeFile(folder / "modules" / "probe" / "probe.go", "package probe\n");
  const PhScriptPackage probe{.name = "example.com/probe",
                              .source = "modules/probe"};
  const PhScriptPackage asked{
      .name = "corp.example/team/a", .version = "v1", .source = "company"};
  set<PhScriptPackage>("packages", {asked, probe});
  status = settled();
  EXPECT_EQ(status.locked.size(), 3u) << status.output;
  EXPECT_NE(std::ranges::find(status.locked, first[0]), status.locked.end());
  ASSERT_TRUE(packages->update("go"));
  status = settled();
  EXPECT_NE(std::ranges::find(
                status.locked,
                PhScriptPackageVersion{"corp.example/team/a", "v1.3.0"}),
            status.locked.end())
      << status.diagnostic.message << "\n"
      << status.output;

  for (const char *written :
       {"go.mod", "go.sum", ".phantom/go/packages.fetched"}) {
    const std::string text = readAll(folder / written);
    EXPECT_FALSE(text.empty()) << written;
    EXPECT_EQ(text.find("s3cret"), std::string::npos) << text;
    EXPECT_EQ(text.find("127.0.0.1"), std::string::npos) << text;
  }
  server.stop();
}

// Another program's module in the same folder is not the scripts' to replace.
TEST_F(PhantomGoPackagesTest, AGoModOfSomebodysIsLeftAlone) {
  const std::string theirs = "module example.com/theirs\n\ngo 1.24\n";
  writeFile(folder / "go.mod", theirs);
  const PhScriptModuleResult built =
      load("some", "package scripts\n\nimport \"phantom/engine\"\n\n"
                   "type Some struct{ engine.Component3d }\n");
  EXPECT_FALSE(built.success);
  EXPECT_NE(built.diagnostic.find("go.mod"), std::string::npos)
      << built.diagnostic;
  EXPECT_EQ(readAll(folder / "go.mod"), theirs);
}
