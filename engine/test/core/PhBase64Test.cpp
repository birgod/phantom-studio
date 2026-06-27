#include "PhBase64.hpp"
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
