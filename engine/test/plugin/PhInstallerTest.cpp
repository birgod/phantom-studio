// The installer of an exported application, and how its programs are signed.

#include <os/PhFilePath.hpp>
#include <plugin/PhInstaller.hpp>
#include <plugin/PhProgramSigning.hpp>

#include <cstdint>
#include <cstring>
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

// A program for Windows, as far as its header goes.
std::string program(bool isWide, bool isSigned) {
  std::string bytes(1024, '\0');
  const auto put = [&](size_t at, uint32_t value) {
    std::memcpy(bytes.data() + at, &value, sizeof(value));
  };
  bytes[0] = 'M';
  bytes[1] = 'Z';
  put(0x3C, 128);
  put(128, 0x4550);
  put(128 + 24, isWide ? 0x20B : 0x10B);
  put(128 + 24 + (isWide ? 112 : 96) + 4 * 8 + 4, isSigned ? 4096 : 0);
  return bytes;
}

PhInstaller installerOf(const fs::path &root) {
  write(root / "Show" / "Show.exe", program(true, false));
  write(root / "Show" / "project" / "a.txt", "a");
  write(root / "Show" / "project" / "deep er" / u8"映像$1.txt", "b");
  return {.app = {.name = "Show", .company = "R&D", .version = "1.2 beta"},
          .program = "Show.exe",
          .folder = root / "Show",
          .file = root / "Show-1.2_beta-setup.exe"};
}

} // namespace

TEST(PhInstaller, RemovesWhatItPutThereAndNothingElse) {
  const fs::path root = phTestFile("installer-script");
  PhInstaller installer = installerOf(root);
  EXPECT_EQ(phInstallerName(installer.app), "Show-1.2_beta-setup.exe");
  const std::string script = phInstallerScript(installer, {});
  const auto has = [&](const std::string &text) {
    return script.find(text) != std::string::npos;
  };
  EXPECT_TRUE(has("InstallDir \"$LOCALAPPDATA\\Programs\\R&D\\Show\"\n"));
  EXPECT_TRUE(has("VIProductVersion \"1.2.0.0\"\n"));
  EXPECT_TRUE(has("  SetOutPath \"$INSTDIR\\project\\deep er\"\n"));
  // A $ of a name is no variable.
  EXPECT_TRUE(has("  Delete \"$INSTDIR\\project\\deep er\\映像$$1.txt\"\n"));
  // What is inside goes before the folder it is in.
  EXPECT_LT(script.find("  RMDir \"$INSTDIR\\project\\deep er\"\n"),
            script.find("  RMDir \"$INSTDIR\\project\"\n"));
  // Never a folder with all there is in it.
  EXPECT_FALSE(has("RMDir /r"));
  EXPECT_FALSE(has("!uninstfinalize"));

  // The command is not in the script, as there may be a password in it.
  installer.signer =
      PhProgramSigner{"C:/sign tool.exe", {"/p", "secret", "{file}", "/now"}};
  const std::string isSigned = phInstallerScript(installer, {});
  EXPECT_NE(isSigned.find("!uninstfinalize "
                          "\"%PH_SIGN_BEFORE%%1%PH_SIGN_AFTER%\" = 0\n"),
            std::string::npos);
  EXPECT_EQ(isSigned.find("secret"), std::string::npos);
}

TEST(PhInstaller, IsMadeInOneFile) {
  const std::string maker = phFindInstallerMaker();
  if (maker.empty())
    GTEST_SKIP() << "NSIS is not on this machine";
  const fs::path root = phTestFile("installer-made");
  const PhInstaller installer = installerOf(root);
  ASSERT_EQ(phMakeInstaller(installer, maker), "");
  std::ifstream in(installer.file, std::ios::binary);
  const std::string bytes((std::istreambuf_iterator<char>(in)), {});
  EXPECT_EQ(bytes.substr(0, 2), "MZ");

  // One that cannot be written says why.
  PhInstaller nowhere = installer;
  nowhere.file = root / "missing" / "setup.exe";
  EXPECT_NE(phMakeInstaller(nowhere, maker), "");
}

TEST(PhProgramSigner, SignsWithTheCertificateOrAsItIsTold) {
  std::string error;
  PhSigningSettings settings;
  settings.tool = "signer";
  EXPECT_FALSE(PhProgramSigner::of(settings, error));
  EXPECT_NE(error.find("certificate"), std::string::npos);

  settings.certificate = "A1 b2 C3";
  settings.timestamp = "http://time";
  auto signer = PhProgramSigner::of(settings, error);
  ASSERT_TRUE(signer);
  // All of them at once.
  EXPECT_EQ(signer->runsFor({"a.exe", "b c.dll"}),
            (std::vector<std::vector<std::string>>{
                {"sign", "/sha1", "A1b2C3", "/fd", "sha256", "/tr",
                 "http://time", "/td", "sha256", "a.exe", "b c.dll"}}));
  EXPECT_EQ(signer->commandLine().second, "\"");

  settings.arguments = {"--in={file}", "--fast"};
  signer = PhProgramSigner::of(settings, error);
  ASSERT_TRUE(signer);
  EXPECT_EQ(signer->runsFor({"a.exe", "b.dll"}),
            (std::vector<std::vector<std::string>>{{"--in=a.exe", "--fast"},
                                                   {"--in=b.dll", "--fast"}}));
  EXPECT_EQ(signer->commandLine(), (std::pair<std::string, std::string>{
                                       "\"signer\" \"--in=", "\" \"--fast\""}));

  settings.arguments = {"--fast"};
  EXPECT_FALSE(PhProgramSigner::of(settings, error));
  EXPECT_NE(error.find("{file}"), std::string::npos);
  settings.arguments = {"{file}", "{secret:nobody-has-this}"};
  EXPECT_FALSE(PhProgramSigner::of(settings, error));
  EXPECT_NE(error.find("nobody-has-this"), std::string::npos);
}

TEST(PhProgramSigner, LeavesTheSignaturesOfOthers) {
  const fs::path root = phTestFile("unsigned");
  write(root / "ours.dll", program(true, false));
  write(root / "theirs.dll", program(true, true));
  write(root / "in" / "old.exe", program(false, false));
  write(root / "in" / "old signed.exe", program(false, true));
  write(root / "letter.exe", "MZ, it began");
  write(root / "empty.dll", "");
  EXPECT_EQ(
      phUnsignedPrograms(root),
      (std::vector<fs::path>{root / "in" / "old.exe", root / "ours.dll"}));
}
