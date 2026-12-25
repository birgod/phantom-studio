// What an exported application is handed on as on macOS and Linux.

#include <os/PhFilePath.hpp>
#include <os/PhProcess.hpp>
#include <plugin/PhExportedApp.hpp>
#include <plugin/PhLinuxArchive.hpp>
#include <plugin/PhMacApplication.hpp>

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>
#include <vector>

#include "../PhTestDirectories.hpp"
#include <gtest/gtest.h>

namespace {

namespace fs = std::filesystem;

void write(const fs::path &file, const std::string &text) {
  fs::create_directories(file.parent_path());
  std::ofstream(file, std::ios::binary) << text;
}

[[maybe_unused]] std::string read(const fs::path &file) {
  std::ifstream in(file, std::ios::binary);
  return {std::istreambuf_iterator<char>(in), {}};
}

PhExportedApp appOf(const std::string &name, const std::string &company = {},
                    const std::string &version = {}) {
  PhExportedApp app;
  app.name = name;
  app.company = company;
  app.version = version;
  return app;
}

} // namespace

TEST(PhPackaging, KeepsApplicationsApart) {
  EXPECT_EQ(appOf("Show").identifier(), "app.show");
  EXPECT_EQ(appOf("My Show!", "R&D").identifier(), "app.r-d.my-show");
  // Letters an identifier cannot have still make a difference.
  const std::string one = appOf("動き").identifier();
  EXPECT_NE(one, appOf("光").identifier());
  EXPECT_EQ(one, appOf("動き").identifier());
  EXPECT_EQ(one.find_first_not_of("abcdefghijklmnopqrstuvwxyz0123456789.-"),
            std::string::npos)
      << one;
  EXPECT_TRUE(appOf("Show 動き").identifier().starts_with("app.show-x"));

  EXPECT_EQ(appOf("Show", "", "1.2 beta").fileName(), "Show-1.2_beta");
  EXPECT_EQ(appOf("Show").fileName(), "Show");
}

TEST(PhPackaging, KnowsAnExportFromAFolderOfApplications) {
  const fs::path root = phTestFile("packaging-is-in/x").parent_path();
  fs::remove_all(root);
  EXPECT_FALSE(PhExportedApp::isIn(root));
  const auto resources = [&](const char *folder, const char *bundle) {
    const fs::path path = root / folder / bundle / "Contents" / "Resources";
    fs::create_directories(path);
    return path;
  };
  ASSERT_TRUE(appOf("Show").write(resources("mac", "Show.app")));
  write(root / "mac" / "credits.txt", "by someone");
  EXPECT_TRUE(PhExportedApp::isIn(root / "mac"));
  // Two are where somebody keeps them.
  ASSERT_TRUE(appOf("Other").write(resources("mac", "Other.app")));
  EXPECT_FALSE(PhExportedApp::isIn(root / "mac"));
  // So is one of somebody else's.
  resources("theirs", "Letters.app");
  EXPECT_FALSE(PhExportedApp::isIn(root / "theirs"));
  fs::create_directories(root / "flat");
  ASSERT_TRUE(appOf("Show").write(root / "flat"));
  write(root / "flat" / "Show.exe", "MZ");
  EXPECT_TRUE(PhExportedApp::isIn(root / "flat"));
}

TEST(PhPackaging, TellsMacOSWhatItIs) {
  const std::string info =
      phMacInfo(appOf("A&B <動き>", "R&D", "1.2.3.4 beta"), "Icon", "13.0");
  const auto has = [&](const std::string &key, const std::string &value) {
    return info.find("<key>" + key + "</key>\n    <string>" + value +
                     "</string>") != std::string::npos;
  };
  EXPECT_TRUE(has("CFBundleExecutable", "A&amp;B &lt;動き&gt;")) << info;
  EXPECT_TRUE(has("CFBundleShortVersionString", "1.2.3.4 beta")) << info;
  EXPECT_TRUE(has("CFBundleVersion", "1.2.3")) << info;
  EXPECT_TRUE(has("CFBundleIconFile", "Icon")) << info;
  EXPECT_NE(info.find("NSCameraUsageDescription"), std::string::npos);
  EXPECT_EQ(phMinimumSystemOf(info), "13.0");

  // What is not known is not said.
  const std::string bare = phMacInfo(appOf("Show"), "", "");
  EXPECT_EQ(bare.find("CFBundleIconFile"), std::string::npos);
  EXPECT_EQ(bare.find("LSMinimumSystemVersion"), std::string::npos);
  EXPECT_NE(bare.find("<key>CFBundleVersion</key>\n    <string>1</string>"),
            std::string::npos);
  EXPECT_EQ(phMinimumSystemOf(bare), "");
  EXPECT_EQ(phMinimumSystemOf(""), "");
}

TEST(PhPackaging, PutsPicturesIntoAnIconOfMacOS) {
  const std::vector<uint8_t> icon =
      phMacIcon({{32, {'a', 'b'}}, {48, {'n', 'o'}}, {1024, {'c'}}});
  // One of 32 is there for its size and as a finer 16; 48 is no size there.
  const std::vector<uint8_t> expected = {
      'i', 'c', 'n', 's', 0,   0,   0,   37,  'i', 'c', 'p', '5', 0,
      0,   0,   10,  'a', 'b', 'i', 'c', '1', '1', 0,   0,   0,   10,
      'a', 'b', 'i', 'c', '1', '0', 0,   0,   0,   9,   'c'};
  EXPECT_EQ(icon, expected);
  EXPECT_TRUE(phMacIcon({{48, {'n'}}}).empty());
  EXPECT_TRUE(phMacIcon({}).empty());
}

// The script as a person runs it, out of the archive.
TEST(PhPackaging, InstallsFromAnArchiveOnLinux) {
  const std::string name = "It's $HOME `50%`";
  const PhExportedApp app = appOf(name, "R&D", "1.0");
  const std::string script = phInstallScript(app, name, true);
  EXPECT_NE(script.find("name='It'\\''s $HOME `50%`'\n"), std::string::npos);
  EXPECT_NE(script.find("id='app.r-d.it-s-home-50'\n"), std::string::npos)
      << script.substr(0, 400);
#ifndef _WIN32
  const fs::path root = phTestFile("packaging-linux/x").parent_path();
  fs::remove_all(root);
  const fs::path folder = root / "export" / "Show";
  write(folder / name, "#!/bin/sh\n");
  fs::permissions(folder / name, fs::perms(0755));
  write(folder / "project" / "動き 1.txt", "a");
  write(folder / kPhInstallIcon, "PNG");
  write(folder / kPhInstallScript, script);
  fs::create_symlink("project", folder / "link");
  ASSERT_EQ(phMakeArchive(folder, root / "Show.tar.gz",
                          PhProcess::findProgram("tar")),
            "");
  fs::create_directories(root / "download");
  ASSERT_EQ(PhProcess::run(PhProcess::findProgram("tar"),
                           {"-xzf", PhFilePath::toUtf8(root / "Show.tar.gz"),
                            "-C", PhFilePath::toUtf8(root / "download")}),
            "");

  const fs::path user = root / "a user";
  fs::create_directories(user);
  const std::vector<PhProcess::EnvVar> environment = {
      {"HOME", PhFilePath::toUtf8(user)},
      {"XDG_DATA_HOME", PhFilePath::toUtf8(user / "data")}};
  const auto run = [&](const fs::path &from, std::vector<std::string> args) {
    args.insert(args.begin(), PhFilePath::toUtf8(from / kPhInstallScript));
    return PhProcess::run("/bin/sh", args, environment);
  };
  const fs::path home = user / ".local" / "opt" / app.identifier();
  const fs::path entry =
      user / "data" / "applications" / (app.identifier() + ".desktop");
  ASSERT_EQ(run(root / "download" / "Show", {}), "");
  EXPECT_TRUE(fs::is_symlink(home / "link"));
  EXPECT_EQ(read(home / "project" / "動き 1.txt"), "a");
  EXPECT_NE(fs::status(home / name).permissions() & fs::perms::owner_exec,
            fs::perms::none);
  const std::string said = read(entry);
  EXPECT_NE(said.find("Name=" + name + "\n"), std::string::npos) << said;
  EXPECT_NE(said.find("/It's \\\\$HOME \\\\`50%%\\\\`\"\n"), std::string::npos)
      << said;

  // A later one leaves nothing of the earlier one, and what a person put
  // there: a key.
  write(home / "Show.phkey", "key");
  fs::remove(root / "download" / "Show" / "project" / "動き 1.txt");
  write(root / "download" / "Show" / "project" / "new.txt", "b");
  ASSERT_EQ(run(root / "download" / "Show", {}), "");
  EXPECT_FALSE(fs::exists(home / "project" / "動き 1.txt"));
  EXPECT_TRUE(fs::exists(home / "project" / "new.txt"));
  EXPECT_TRUE(fs::exists(home / "Show.phkey"));

  // It takes itself away, and not onto itself.
  EXPECT_NE(run(home, {}), "");
  EXPECT_TRUE(fs::exists(home / "project" / "new.txt"));
  EXPECT_NE(run(home, {"--what"}), "");
  ASSERT_EQ(run(home, {"--remove"}), "");
  EXPECT_FALSE(fs::exists(entry));
  EXPECT_EQ(std::distance(fs::directory_iterator(home), {}), 1);
  EXPECT_TRUE(fs::exists(home / "Show.phkey"));
#endif
}
