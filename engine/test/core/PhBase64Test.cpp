#include "core/PhBase64.hpp"

#include <vector>

#include <gtest/gtest.h>

namespace {
std::string enc(const std::string &s) {
  return phBase64Encode(reinterpret_cast<const uint8_t *>(s.data()), s.size());
}
} // namespace

TEST(PhBase64Test, Rfc4648Vectors) {
  EXPECT_EQ(enc(""), "");
  EXPECT_EQ(enc("f"), "Zg==");
  EXPECT_EQ(enc("fo"), "Zm8=");
  EXPECT_EQ(enc("foo"), "Zm9v");
  EXPECT_EQ(enc("foob"), "Zm9vYg==");
  EXPECT_EQ(enc("fooba"), "Zm9vYmE=");
  EXPECT_EQ(enc("foobar"), "Zm9vYmFy");
}

TEST(PhBase64Test, NullAndEmpty) {
  EXPECT_EQ(phBase64Encode(nullptr, 0), "");
  EXPECT_EQ(phBase64Encode(nullptr, 10), "");
}

TEST(PhBase64Test, DecodesWhatItEncodes) {
  const std::vector<std::string> texts = {
      "", "f", "fo", "foo", "foob", "fooba", std::string("\0\xff\x10", 3)};
  for (const std::string &text : texts)
    EXPECT_EQ(phBase64Decode(enc(text)), text);
  EXPECT_EQ(phBase64Decode("Zm9v\nYmFy"), "foobar"); // wrapped lines
  EXPECT_FALSE(phBase64Decode("Zm9v!"));
  EXPECT_FALSE(phBase64Decode("Zg==Zg"));
  EXPECT_FALSE(phBase64Decode("Z"));
}
