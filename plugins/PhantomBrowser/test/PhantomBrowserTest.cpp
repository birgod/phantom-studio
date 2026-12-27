#include <os/PhFilePath.hpp>
#include "PhBrowserAddress.hpp"
#include "PhBrowserPage.hpp"
#include "PhBrowserSurface.hpp"

#include <atomic>
#include <cstring>
#include <filesystem>
#include <fstream>
#include <memory>
#include <thread>
#include <vector>

#include <gtest/gtest.h>

namespace fs = std::filesystem;

namespace {

class PhantomBrowserAddressTest : public ::testing::Test {
protected:
  void SetUp() override {
    root = fs::temp_directory_path() /
           (std::string("ph-browser-address-") +
            ::testing::UnitTest::GetInstance()->current_test_info()->name());
    fs::remove_all(root);
    fs::create_directories(root / "assets" / "pages");
    fs::create_directories(root / "elsewhere");
    PhFilePath::setProjectRoot(root);
    PhFilePath::setAssetsRoot(root / "assets");
  }
  void TearDown() override {
    PhFilePath::setProjectRoot({});
    PhFilePath::setAssetsRoot({});
    fs::remove_all(root);
  }
  static void touch(const fs::path &file) { std::ofstream(file) << "x"; }
  static std::string url(std::string_view written) {
    return PhBrowserAddress::of(written).url;
  }

  fs::path root;
};

} // namespace

TEST_F(PhantomBrowserAddressTest, AnAddressNeedsNoScheme) {
  EXPECT_EQ(url("https://example.com/a?b#c"), "https://example.com/a?b#c");
  EXPECT_EQ(url("  example.com/a "), "https://example.com/a");
  EXPECT_EQ(url("HTTP://example.com"), "HTTP://example.com");
  EXPECT_EQ(url("data:text/html,hello"), "data:text/html,hello");
}

TEST_F(PhantomBrowserAddressTest, OneNearbyIsNotAskedForACertificate) {
  EXPECT_EQ(url("localhost:3000/x"), "http://localhost:3000/x");
  EXPECT_EQ(url("192.168.0.5"), "http://192.168.0.5");
  EXPECT_EQ(url("panel.local/"), "http://panel.local/");
}

TEST_F(PhantomBrowserAddressTest, NothingIsNoMistake) {
  const auto nothing = PhBrowserAddress::of("  ");
  EXPECT_TRUE(nothing.url.empty());
  EXPECT_TRUE(nothing.why.empty());
}

TEST_F(PhantomBrowserAddressTest, WhatItDoesNotOpenIsSaid) {
  for (const char *written : {"ftp://example.com", "chrome://settings",
                              "two words", "assets://pages/none.html"}) {
    const auto address = PhBrowserAddress::of(written);
    EXPECT_TRUE(address.url.empty()) << written;
    EXPECT_FALSE(address.why.empty()) << written;
  }
}

TEST_F(PhantomBrowserAddressTest, AProjectsPageSeesTheAssets) {
  touch(root / "assets" / "pages" / "a b#1.html");
  // A # in a file's name, with nothing after it: the file as it is written.
  EXPECT_EQ(url("assets://pages/a b#1.html"),
            std::string(kPhBrowserSite) + "pages/a%20b%231.html");

  touch(root / "assets" / "pages" / "a b.html");
  const auto address = PhBrowserAddress::of("assets://pages/a b.html?x=1#y");
  EXPECT_EQ(address.url,
            std::string(kPhBrowserSite) + "pages/a%20b.html?x=1#y");
  EXPECT_EQ(address.root, fs::canonical(root / "assets"));
}

TEST_F(PhantomBrowserAddressTest, APageIsFoundByItsNameInTheAssets) {
  touch(root / "assets" / "show.html");
  touch(root / "assets" / "pages" / "p.html");
  EXPECT_EQ(url("show.html?x=1"),
            std::string(kPhBrowserSite) + "show.html?x=1");
  EXPECT_EQ(url("pages/p.html"), std::string(kPhBrowserSite) + "pages/p.html");
  // No site is called that: a name with a mistake in it is not looked for on
  // the internet.
  const auto missing = PhBrowserAddress::of("shwo.html");
  EXPECT_TRUE(missing.url.empty());
  EXPECT_FALSE(missing.why.empty());
  EXPECT_EQ(url("example.com/index.html"), "https://example.com/index.html");
}

TEST_F(PhantomBrowserAddressTest, APageFromElsewhereSeesItsOwnFolder) {
  touch(root / "elsewhere" / "p.html");
  const auto address =
      PhBrowserAddress::of(PhFilePath::toUtf8(root / "elsewhere" / "p.html"));
  EXPECT_EQ(address.url, std::string(kPhBrowserSite) + "p.html");
  EXPECT_EQ(address.root, fs::canonical(root / "elsewhere"));
}

TEST(PhantomBrowserPixelsTest, ColoursComeOutOfTheirAlpha) {
  // Blue first. Half-covered red; opaque; nothing; white, almost not there.
  const uint8_t from[] = {0, 0, 64, 128, 1, 2, 3, 255, 0, 0, 0, 0, 3, 3, 3, 3};
  uint8_t to[16] = {};
  phBrowserPixels(from, to, 4, false);
  const uint8_t straight[] = {128, 0, 0, 128, 3,   2,   1,   255,
                              0,   0, 0, 0,   255, 255, 255, 3};
  for (int i = 0; i < 16; ++i)
    EXPECT_EQ(to[i], straight[i]) << i;

  phBrowserPixels(from, to, 1, true);
  EXPECT_EQ(to[0], 64);
  EXPECT_EQ(to[3], 255) << "an opaque page has no alpha to go by";
}

TEST(PhantomBrowserPictureTest, TheReaderGetsTheNewestAndOnlyOnce) {
  std::vector<uint64_t> memory(PhBrowserPicture::bytesFor(2, 1) / 8 + 1);
  auto *picture = PhBrowserPicture::make(memory.data(), 2, 1);
  ASSERT_EQ(PhBrowserPicture::in(memory.data(), memory.size() * 8), picture);
  EXPECT_EQ(PhBrowserPicture::in(memory.data(), 4096), nullptr)
      << "less than it says";
  EXPECT_EQ(picture->take(), nullptr);

  picture->back()[0] = 1;
  picture->publish();
  picture->back()[0] = 2;
  picture->publish();
  const uint8_t *got = picture->take();
  ASSERT_NE(got, nullptr);
  EXPECT_EQ(got[0], 2);
  EXPECT_EQ(picture->take(), nullptr);
}

TEST(PhantomBrowserPictureTest, APictureIsNeverHalfOfAnother) {
  constexpr int kSide = 64;
  constexpr size_t kBytes = size_t{kSide} * kSide * 4;
  std::vector<uint64_t> memory(PhBrowserPicture::bytesFor(kSide, kSide) / 8 +
                               1);
  auto *picture = PhBrowserPicture::make(memory.data(), kSide, kSide);
  std::atomic<bool> done = false;
  std::thread writer([&] {
    for (int i = 1; i <= 20000; ++i) {
      std::memset(picture->back(), i & 0xff, kBytes);
      picture->publish();
    }
    done = true;
  });
  int torn = 0;
  int read = 0;
  // Once more after the last of them: the writer may be done before this has
  // looked at all.
  for (bool over = false; !over;) {
    over = done;
    const uint8_t *got = picture->take();
    if (!got)
      continue;
    ++read;
    torn += std::memcmp(got, got + 1, kBytes - 1) != 0;
  }
  writer.join();
  EXPECT_EQ(torn, 0);
  EXPECT_GT(read, 0);
}

TEST(PhantomBrowserSoundTest, WhatIsWrittenIsReadInOrder) {
  const auto sound = std::make_unique<PhBrowserSound>();
  const float left[] = {1, 2, 3};
  const float right[] = {-1, -2, -3};
  const float *channels[] = {left, right};
  float out[8] = {};
  // Far enough to come round the ring.
  for (uint32_t i = 0; i < PhBrowserSound::kFrames; ++i) {
    sound->write(channels, 2, 3);
    ASSERT_EQ(sound->take(out, 4), 3);
    ASSERT_EQ(out[4], 3);
    ASSERT_EQ(out[5], -3);
  }
  sound->write(channels, 1, 1);
  ASSERT_EQ(sound->take(out, 4), 1);
  EXPECT_EQ(out[1], 1) << "one channel is heard on both sides";
}

TEST(PhantomBrowserSoundTest, ItNeverWritesOverWhatIsNotRead) {
  const auto sound = std::make_unique<PhBrowserSound>();
  const std::vector<float> block(1000, 0.5f);
  const float *channels[] = {block.data(), block.data()};
  for (int i = 0; i < 50; ++i)
    sound->write(channels, 2, 1000);
  EXPECT_EQ(sound->written, PhBrowserSound::kFrames);
}
