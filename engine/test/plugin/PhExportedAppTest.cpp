// What makes the runtime an application of its own: its name, its icon, what
// the system shows of it.

#include <codec/PhCodecs.hpp>
#include <core/PhColor.hpp>
#include <core/PhImage.hpp>
#include <os/PhFile.hpp>
#include <os/PhFilePath.hpp>
#include <os/PhProcess.hpp>
#include <plugin/PhExportedApp.hpp>
#include <plugin/PhProgramFile.hpp>

#include <filesystem>
#include <fstream>
#include <string>
#include <vector>

#include "../PhTestDirectories.hpp"
#include <gtest/gtest.h>

#ifdef _WIN32
#define WIN32_LEAN_AND_MEAN
#define NOMINMAX
#include <windows.h>
#endif

namespace {
namespace fs = std::filesystem;

std::string made(const PhImage &picture, const char *name) {
  const std::string file = PhFilePath::toUtf8(phTestFile(name));
  EXPECT_TRUE(PhWriteImage(file, picture));
  return file;
}

std::vector<int> sizesOf(const std::vector<PhProgramIcon> &icons) {
  std::vector<int> sizes;
  for (const PhProgramIcon &icon : icons)
    sizes.push_back(icon.size);
  return sizes;
}

PhImage decoded(const PhProgramIcon &icon) {
  PhImage image;
  EXPECT_TRUE(
      PhDecodeImage(icon.bytes.data(), icon.bytes.size(), image, "png"));
  return image;
}
} // namespace

TEST(PhExportedAppTest, TakesTheNamesAProgramAndAFolderCanHave) {
  for (const char *fine :
       {"Show", "My Show 2", "動き", "v1.2", "Conductor", "com0", "A&B's"})
    EXPECT_EQ(PhExportedApp::problemWithName(fine), "") << fine;
  for (const char *wrong :
       {"", "a/b", "a\\b", "What?", "C:", "tab\there", ".hidden", "dot.",
        " Show", "Show ", "con", "NUL.show", "Lpt1", "PhantomStudio",
        "phantomruntime"})
    EXPECT_NE(PhExportedApp::problemWithName(wrong), "") << wrong;
  EXPECT_NE(PhExportedApp::problemWithName(std::string(65, 'a')), "");
}

TEST(PhExportedAppTest, IsWhatItsFileSays) {
  const fs::path folder = phTestFile("app/x").parent_path();
  fs::create_directories(folder);
  EXPECT_FALSE(PhExportedApp::read(folder));
  PhExportedApp app;
  app.name = "動き";
  app.company = "Studio \"A\"";
  app.version = "2.1";
  app.remoteManagement = true;
  app.siteSetup = false;
  ASSERT_TRUE(app.write(folder));
  const auto found = PhExportedApp::read(folder);
  ASSERT_TRUE(found);
  EXPECT_EQ(found->name, app.name);
  EXPECT_EQ(found->company, app.company);
  EXPECT_EQ(found->version, app.version);
  EXPECT_TRUE(found->remoteManagement);
  EXPECT_FALSE(found->siteSetup);

  // One without a name is none: its settings would be nowhere.
  app.name.clear();
  ASSERT_TRUE(app.write(folder));
  EXPECT_FALSE(PhExportedApp::read(folder));
}

TEST(PhProgramFileTest, MakesAnIconOfAPictureAtEverySizeItHas) {
  std::string error;
  const auto large = PhImage::createSolid(300, 300, PhColor(1.0f, 0.0f, 0.0f));
  EXPECT_EQ(sizesOf(phReadProgramIcon(made(*large, "large.png"), error)),
            (std::vector<int>{16, 24, 32, 48, 64, 128, 256}))
      << error;
  const auto small = PhImage::createSolid(40, 40, PhColor(1.0f, 0.0f, 0.0f));
  EXPECT_EQ(sizesOf(phReadProgramIcon(made(*small, "small.png"), error)),
            (std::vector<int>{16, 24, 32}));

  // One that is not square stands in the middle, nothing beside it.
  const auto wide = PhImage::createSolid(256, 128, PhColor(0.0f, 1.0f, 0.0f));
  const auto icons = phReadProgramIcon(made(*wide, "wide.png"), error);
  ASSERT_FALSE(icons.empty()) << error;
  const PhImage tiny = decoded(icons.front());
  ASSERT_EQ(tiny.width(), 16);
  ASSERT_EQ(tiny.height(), 16);
  const auto pixel = [&](int x, int y) {
    return tiny.data() + (y * tiny.width() + x) * tiny.channels();
  };
  ASSERT_EQ(tiny.channels(), 4);
  EXPECT_EQ(pixel(8, 0)[3], 0);
  EXPECT_EQ(pixel(8, 8)[3], 255);
  EXPECT_EQ(pixel(8, 8)[1], 255);
  EXPECT_EQ(pixel(8, 8)[0], 0);
}

TEST(PhProgramFileTest, ReadsAnIcoAsItIsAndSaysWhatItCannotRead) {
  // One entry: 32 by 32, four bytes of picture after the header.
  const std::vector<uint8_t> ico{0,  0, 1, 0,  1,   0,   32,  32, 0,
                                 0,  1, 0, 32, 0,   4,   0,   0,  0,
                                 22, 0, 0, 0,  'i', 'c', 'o', 'n'};
  const auto write = [](const char *name, const std::vector<uint8_t> &bytes) {
    const fs::path file = phTestFile(name);
    std::ofstream(file, std::ios::binary)
        .write(reinterpret_cast<const char *>(bytes.data()),
               static_cast<std::streamsize>(bytes.size()));
    return PhFilePath::toUtf8(file);
  };
  std::string error;
  const auto icons = phReadProgramIcon(write("fine.ico", ico), error);
  ASSERT_EQ(sizesOf(icons), std::vector<int>{32}) << error;
  EXPECT_EQ(icons[0].bytes, (std::vector<uint8_t>{'i', 'c', 'o', 'n'}));

  // Cut short.
  const std::vector<uint8_t> torn(ico.begin(), ico.end() - 1);
  EXPECT_TRUE(phReadProgramIcon(write("torn.ico", torn), error).empty());
  EXPECT_NE(error.find("torn.ico"), std::string::npos) << error;
  EXPECT_TRUE(phReadProgramIcon("no/such/icon.png", error).empty());
  EXPECT_NE(error.find("icon.png"), std::string::npos) << error;
}

#ifdef _WIN32
TEST(PhProgramFileTest, AProgramIsShownAsTheApplicationAndOpensNoConsole) {
  const fs::path program = phTestFile("動き.exe");
  fs::copy_file(PhFilePath::fromUtf8(PhProcess::currentProgram()), program,
                fs::copy_options::overwrite_existing);
  std::string error;
  PhProgramLook look;
  look.name = "動き";
  look.company = "Company";
  look.version = "2.10.3";
  look.icon = phReadProgramIcon(
      made(*PhImage::createSolid(64, 64, PhColor(1.0f, 0.0f, 0.0f)),
           "icon.png"),
      error);
  ASSERT_EQ(look.icon.size(), 5u) << error;
  ASSERT_EQ(phDressProgram(PhFilePath::toUtf8(program), look), "");

  std::ifstream file(program, std::ios::binary);
  uint32_t header = 0;
  uint16_t subsystem = 0;
  file.seekg(0x3C).read(reinterpret_cast<char *>(&header), 4);
  file.seekg(header + 24 + 68).read(reinterpret_cast<char *>(&subsystem), 2);
  EXPECT_EQ(subsystem, IMAGE_SUBSYSTEM_WINDOWS_GUI);
  file.close();

  const HMODULE module =
      LoadLibraryExW(program.c_str(), nullptr, LOAD_LIBRARY_AS_DATAFILE);
  ASSERT_NE(module, nullptr);
  // By number: RT_ICON and the others are of the ANSI kind in this build.
  constexpr WORD kIcon = 3, kIconGroup = 14, kVersion = 16, kManifest = 24;
  const auto resource = [&](WORD type, WORD id) {
    std::vector<uint8_t> bytes;
    if (const HRSRC found = FindResourceW(module, MAKEINTRESOURCEW(id),
                                          MAKEINTRESOURCEW(type))) {
      const auto *data = static_cast<const uint8_t *>(
          LockResource(LoadResource(module, found)));
      bytes.assign(data, data + SizeofResource(module, found));
    }
    return bytes;
  };
  EXPECT_EQ(resource(kIcon, 5), look.icon[4].bytes);
  const auto group = resource(kIconGroup, 1);
  ASSERT_EQ(group.size(), 6u + 5 * 14);
  EXPECT_EQ(group[4], 5);
  // The manifest that makes its paths UTF-8 is still in it.
  EXPECT_FALSE(resource(kManifest, 1).empty());
  const auto version = resource(kVersion, 1);
  FreeLibrary(module);

  const std::wstring text(reinterpret_cast<const wchar_t *>(version.data()),
                          version.size() / sizeof(wchar_t));
  EXPECT_NE(text.find(L"2.10.3"), std::wstring::npos);
  EXPECT_NE(text.find(L"Company"), std::wstring::npos);

  // As Windows itself reads it.
  using SizeOf = DWORD(WINAPI *)(LPCWSTR, LPDWORD);
  using Info = BOOL(WINAPI *)(LPCWSTR, DWORD, DWORD, LPVOID);
  using Query = BOOL(WINAPI *)(LPCVOID, LPCWSTR, LPVOID *, PUINT);
  const HMODULE reader = LoadLibraryW(L"version.dll");
  ASSERT_NE(reader, nullptr);
  const auto sizeOf = reinterpret_cast<SizeOf>(
      GetProcAddress(reader, "GetFileVersionInfoSizeW"));
  const auto info =
      reinterpret_cast<Info>(GetProcAddress(reader, "GetFileVersionInfoW"));
  const auto query =
      reinterpret_cast<Query>(GetProcAddress(reader, "VerQueryValueW"));
  DWORD ignored = 0;
  std::vector<uint8_t> block(sizeOf(program.c_str(), &ignored));
  ASSERT_FALSE(block.empty());
  ASSERT_TRUE(
      info(program.c_str(), 0, static_cast<DWORD>(block.size()), block.data()));
  void *value = nullptr;
  UINT length = 0;
  ASSERT_TRUE(query(block.data(),
                    L"\\StringFileInfo\\040904B0\\FileDescription", &value,
                    &length));
  EXPECT_EQ(std::wstring(static_cast<const wchar_t *>(value)), L"動き");
  ASSERT_TRUE(query(block.data(), L"\\", &value, &length));
  // VS_FIXEDFILEINFO, whose third word is the version's first half.
  EXPECT_EQ(static_cast<const DWORD *>(value)[2], MAKELONG(10, 2));
  FreeLibrary(reader);
}
#endif
