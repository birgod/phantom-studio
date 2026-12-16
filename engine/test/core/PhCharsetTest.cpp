#include "core/PhCharset.hpp"

#include <gtest/gtest.h>

namespace {

std::string utf8(std::string_view bytes, std::string_view charset) {
  return phToUtf8(bytes, charset).value_or("<unknown charset>");
}

} // namespace

TEST(PhCharset, Iso2022JpIsRead) {
  EXPECT_EQ(utf8("\x1B\x24\x42\x24\x33\x24\x73\x24\x4B\x24\x41\x24\x4F"
                 "\x1B\x28\x42 and ASCII",
                 "ISO-2022-JP"),
            "こんにちは and ASCII");
}

// Windows and phones put their own characters in ISO-2022-JP (CP50220):
// circled digits (row 13) and the IBM ones (rows 89-92), and half-width
// katakana. Read strictly, the whole subject would be lost.
TEST(PhCharset, Iso2022JpTakesWhatWindowsPutsInIt) {
  EXPECT_EQ(utf8("\x1B$B\x2D\x21\x1B(B", "iso-2022-jp"), "①");
  EXPECT_EQ(utf8("\x1B$B\x79\x21\x1B(B", "iso-2022-jp"), "纊");
  EXPECT_EQ(utf8("\x1B(I\x31\x1B(B", "iso-2022-jp"), "ｱ");
  EXPECT_EQ(utf8("a\x0E\x31\x0F"
                 "b",
                 "iso-2022-jp"),
            "aｱb");
}

TEST(PhCharset, Iso2022JpCarriesOnPastWhatItCannotRead) {
  // JIS X 0212 has no CP932 form; the text around it survives.
  EXPECT_EQ(utf8("A\x1B$(D\x30\x21\x1B(BZ", "iso-2022-jp"), "A\xEF\xBF\xBDZ");
  // A line ends the two-byte set even when the writer did not say so.
  EXPECT_EQ(utf8("\x1B$B\x24\x33\nabc", "iso-2022-jp"), "こ\nabc");
}

TEST(PhCharset, JapaneseEncodingsAreReadAsWindowsWritesThem) {
  EXPECT_EQ(utf8("\x93\xFA\x96\x7B\x8C\xEA\x87\x40", "Shift_JIS"), "日本語①");
  EXPECT_EQ(utf8("\x93\xFA\x96\x7B\x8C\xEA", "x-sjis"), "日本語");
  EXPECT_EQ(utf8("\xC6\xFC\xCB\xDC\xB8\xEC", "EUC-JP"), "日本語");
}

TEST(PhCharset, OtherCharsetsGoThroughTheSystem) {
  EXPECT_EQ(utf8("\xC7\xD1\xB1\xB9\xBE\xEE", "ks_c_5601-1987"), "한국어");
  EXPECT_EQ(utf8("\xD6\xD0\xCE\xC4", "GB2312"), "中文");
  EXPECT_EQ(utf8("\xA4\xA4\xA4\xE5", "big5"), "中文");
  EXPECT_EQ(utf8("\xD0\xD2\xC9\xD7\xC5\xD4", "KOI8-R"), "привет");
  EXPECT_EQ(utf8("\xA4", "ISO-8859-15"), "€");
}

// What mail labelled Latin-1 almost always is: Windows' superset, with its
// curly quotes in the C1 range.
TEST(PhCharset, Latin1IsReadAsWindows1252) {
  EXPECT_EQ(utf8("caf\xE9", "iso-8859-1"), "café");
  EXPECT_EQ(utf8("\x93quoted\x94", "ISO-8859-1"), "“quoted”");
}

TEST(PhCharset, LabelsAreTakenLoosely) {
  EXPECT_EQ(utf8("\x93\xFA", " \"SHIFT_JIS\" "), "日");
  EXPECT_EQ(utf8("caf\xE9", "Windows-1252"), "café");
}

TEST(PhCharset, AnUnknownCharsetSaysSo) {
  EXPECT_FALSE(phToUtf8("abc", "x-made-up").has_value());
  EXPECT_FALSE(phToUtf8("abc", "iso-8859-99").has_value());
}

TEST(PhCharset, BytesThatAreNotCharactersBecomeReplacements) {
  // A byte no character starts with, in the middle; the rest is read.
  EXPECT_EQ(utf8("\x93\xFA\xFF"
                 "A",
                 "shift_jis"),
            "日\xEF\xBF\xBD"
            "A");
  EXPECT_EQ(utf8("ok\xFFok", "utf-8"), "ok\xEF\xBF\xBDok");
}

// Text labelled as seven-bit that is UTF-8 was written by a program that
// kept the label: read it as what it is.
TEST(PhCharset, MislabelledUtf8IsKept) {
  EXPECT_EQ(utf8("日本語", "us-ascii"), "日本語");
  EXPECT_EQ(utf8("日本語", "iso-2022-jp"), "日本語");
  EXPECT_EQ(utf8("", ""), "");
}

TEST(PhCharset, Utf8IsChecked) {
  EXPECT_TRUE(phIsValidUtf8("日本語 abc"));
  EXPECT_FALSE(phIsValidUtf8("\xC0\x80"));         // overlong
  EXPECT_FALSE(phIsValidUtf8("\xED\xA0\x80"));     // a surrogate
  EXPECT_FALSE(phIsValidUtf8("\xF4\x90\x80\x80")); // past U+10FFFF
  EXPECT_FALSE(phIsValidUtf8("\xE3\x81"));         // cut short
  EXPECT_EQ(phValidUtf8("a\xE3\x81"), "a\xEF\xBF\xBD\xEF\xBF\xBD");
}

// Read here, the same on every system: by its mark, else big-endian.
TEST(PhCharset, Utf16ByItsMarkOrItsLabel) {
  const std::string little("\xFF\xFE"
                           "h\0\x3D\xD8\x00\xDE",
                           8);
  EXPECT_EQ(phToUtf8(little, "UTF-16"), "h\xF0\x9F\x98\x80");
  EXPECT_EQ(phToUtf8(std::string("\0h\0i", 4), "utf-16"), "hi");
  EXPECT_EQ(phToUtf8(std::string("h\0i\0", 4), "UTF-16LE"), "hi");
  EXPECT_EQ(phToUtf8(std::string("\x65\xE5\x67\x2C", 4), "UTF-16BE"), "日本");
  // A lone surrogate, and a byte left over.
  EXPECT_EQ(phToUtf8(std::string("\x00\xD8h\0x", 5), "UTF-16LE"),
            "\xEF\xBF\xBDh\xEF\xBF\xBD");
}
