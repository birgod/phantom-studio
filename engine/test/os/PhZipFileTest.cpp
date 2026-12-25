#include "os/PhZipFile.hpp"

#include "os/PhFilePath.hpp"

#include <cstdint>
#include <filesystem>
#include <fstream>
#include <iterator>
#include <string>

#include <gtest/gtest.h>
#include <miniz.h>

namespace fs = std::filesystem;

class PhZipFileTest : public ::testing::Test {
protected:
  PhZipFileTest() {
    // A name outside the code page of a Windows in English.
    _dir =
        fs::temp_directory_path() /
        PhFilePath::fromUtf8("ph-zip-照明-" +
                             std::to_string(reinterpret_cast<uintptr_t>(this)));
    fs::create_directories(_dir);
  }
  ~PhZipFileTest() override {
    std::error_code ignored;
    fs::remove_all(_dir, ignored);
  }

  std::string path() const { return PhFilePath::toUtf8(_dir / "a.zip"); }
  void write(const std::string &bytes) const {
    std::ofstream(_dir / "a.zip", std::ios::binary) << bytes;
  }
  static std::string zipOf(const std::string &name, const std::string &bytes) {
    mz_zip_archive zip{};
    mz_zip_writer_init_heap(&zip, 0, 0);
    mz_zip_writer_add_mem(&zip, "first.txt", "one", 3, 0);
    mz_zip_writer_add_mem(&zip, name.c_str(), bytes.data(), bytes.size(),
                          MZ_BEST_COMPRESSION);
    void *made = nullptr;
    size_t size = 0;
    mz_zip_writer_finalize_heap_archive(&zip, &made, &size);
    std::string out(static_cast<const char *>(made), size);
    mz_free(made);
    mz_zip_writer_end(&zip);
    return out;
  }

private:
  fs::path _dir;
};

TEST_F(PhZipFileTest, AFileIsReadOutOfIt) {
  const std::string text(100000, 'x');
  const std::string zip = zipOf("Description.xml", text);
  ASSERT_LT(zip.size(), 10000u) << "packed";
  write(zip);
  EXPECT_EQ(phReadFromZip(path(), "description.xml", 100000), text);
  EXPECT_EQ(phReadFromZip(path(), "first.txt", 100000), "one");
  EXPECT_FALSE(phReadFromZip(path(), "description.xml", 99999)) << "too large";
  EXPECT_FALSE(phReadFromZip(path(), "other.xml", 100000));
}

TEST_F(PhZipFileTest, ItIsListedAndUnpackedToFiles) {
  const std::string text = std::string(100000, 'x') + "end";
  write(zipOf("maps/Color.txt", text));
  const auto entries = phListZip(path());
  ASSERT_TRUE(entries);
  ASSERT_EQ(entries->size(), 2u);
  EXPECT_EQ((*entries)[0].name, "first.txt");
  EXPECT_EQ((*entries)[1].name, "maps/Color.txt");
  EXPECT_EQ((*entries)[1].size, text.size());

  const fs::path target = PhFilePath::fromUtf8(path()).parent_path() / "new" /
                          PhFilePath::fromUtf8("色.txt");
  EXPECT_FALSE(
      phExtractFromZip(path(), "maps/color.txt", PhFilePath::toUtf8(target)));
  EXPECT_FALSE(fs::exists(target));
  ASSERT_TRUE(
      phExtractFromZip(path(), "maps/Color.txt", PhFilePath::toUtf8(target)));
  std::ifstream in(target, std::ios::binary);
  EXPECT_EQ(std::string(std::istreambuf_iterator<char>(in), {}), text);

  write("no archive");
  EXPECT_FALSE(phListZip(path()));
  EXPECT_FALSE(phExtractFromZip(path(), "a", PhFilePath::toUtf8(target)));
}

TEST_F(PhZipFileTest, WhatIsNoneGivesNothing) {
  EXPECT_FALSE(phReadFromZip(path(), "a", 100)) << "not there";
  write("");
  EXPECT_FALSE(phReadFromZip(path(), "a", 100));
  write("no archive");
  EXPECT_FALSE(phReadFromZip(path(), "a", 100));
  // Cut off, and broken inside.
  const std::string zip = zipOf("a", std::string(1000, 'x') + "end");
  write(zip.substr(0, zip.size() / 2));
  EXPECT_FALSE(phReadFromZip(path(), "a", 10000));
  // In what is packed of it: after the second file's header, name and extra.
  // What comes before tells the time, which may be any bytes.
  const size_t header = zip.find("PK\x03\x04", 4);
  ASSERT_NE(header, std::string::npos);
  const auto number = [&](size_t at) {
    return static_cast<uint8_t>(zip[at]) +
           256u * static_cast<uint8_t>(zip[at + 1]);
  };
  std::string broken = zip;
  broken[header + 30 + number(header + 26) + number(header + 28) + 2] ^= 0x55;
  write(broken);
  EXPECT_FALSE(phReadFromZip(path(), "a", 10000));
}

TEST_F(PhZipFileTest, OneInMemoryGivesWhatIsWantedOfIt) {
  const std::string text(100000, 'x');
  const std::string zip = zipOf("in/a.txt", text);
  const auto all = [](std::string_view) { return true; };
  auto files = phUnzip(zip, all, text.size() + 3);
  ASSERT_TRUE(files);
  ASSERT_EQ(files->size(), 2u);
  EXPECT_EQ(files->at("first.txt"), "one");
  EXPECT_EQ(files->at("in/a.txt"), text);
  EXPECT_FALSE(phUnzip(zip, all, text.size() + 2)) << "too large together";

  files = phUnzip(
      zip, [](std::string_view name) { return !name.starts_with("in/"); }, 3);
  ASSERT_TRUE(files) << "what is left out may be of any size";
  EXPECT_EQ(files->size(), 1u);

  EXPECT_FALSE(phUnzip("", all, 100));
  EXPECT_FALSE(phUnzip("no archive", all, 100));
  EXPECT_FALSE(phUnzip(zip.substr(0, zip.size() / 2), all, text.size() * 2));
  // One broken inside is not there, and the other is.
  std::string broken = zip;
  broken[zip.find("one")] = 'O';
  files = phUnzip(broken, all, text.size() * 2);
  ASSERT_TRUE(files);
  EXPECT_FALSE(files->contains("first.txt"));
  EXPECT_EQ(files->at("in/a.txt"), text);
}
