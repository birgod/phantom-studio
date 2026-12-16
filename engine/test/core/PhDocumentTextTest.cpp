// What a knowledge base reads of a document: HTML as text, text files in
// whatever encoding they were written.

#include "codec/PhCodecs.hpp"
#include "core/PhHtml.hpp"

#include <algorithm>
#include <cstdint>
#include <string>

#include <gtest/gtest.h>

namespace {

PhDocumentText decode(const std::string &bytes, const std::string &ext) {
  PhDocumentText document;
  std::string error;
  EXPECT_TRUE(PhDecodeDocument(reinterpret_cast<const uint8_t *>(bytes.data()),
                               bytes.size(), document, ext, &error))
      << error;
  return document;
}

} // namespace

TEST(PhHtml, TextLeavesOutWhatIsNotSaid) {
  const std::string text = phHtmlToText(
      "<html><head><title>T</title><style>p{color:red}</style></head><body>"
      "<script>alert(1)</script><p>Fish &amp; chips&nbsp;&#x263A;</p>"
      "<ul><li>one</li><li>two</li></ul><svg><text>no</text></svg>"
      "<p>a<br>b</p></body></html>");
  EXPECT_EQ(text.find("alert"), std::string::npos) << text;
  EXPECT_EQ(text.find("color"), std::string::npos) << text;
  EXPECT_EQ(text.find("no"), std::string::npos) << text;
  EXPECT_NE(text.find("Fish & chips ☺"), std::string::npos) << text;
  EXPECT_NE(text.find("- one\n- two"), std::string::npos) << text;
  EXPECT_NE(text.find("a\nb"), std::string::npos) << text;
}

TEST(PhHtml, HeadingsAsMarkdownForADocument) {
  const std::string html =
      "<h1>Guide</h1><p>Intro.</p><h2>Setup</h2><pre>a  b\n  c</pre>";
  const std::string text = phHtmlToText(html, true);
  EXPECT_NE(text.find("# Guide\n"), std::string::npos) << text;
  EXPECT_NE(text.find("\n## Setup\n"), std::string::npos) << text;
  EXPECT_NE(text.find("a  b\n  c"), std::string::npos) << text;
  EXPECT_EQ(phHtmlToText(html).find('#'), std::string::npos);
  EXPECT_EQ(phHtmlTitle("<head><title> Fish &amp; Chips </title></head>"),
            "Fish & Chips");
  EXPECT_EQ(phHtmlTitle("<p>none</p>"), "");
  EXPECT_EQ(phHtmlEscape("<a href=\"x\">&'"),
            "&lt;a href=&quot;x&quot;&gt;&amp;&#39;");
}

TEST(PhDocumentCodecs, TextInAnyEncoding) {
  EXPECT_EQ(decode("\xEF\xBB\xBF"
                   "a\r\nb\rc",
                   ".txt")
                .text,
            "a\nb\nc");
  EXPECT_EQ(decode(std::string("\xFF\xFE"
                               "h\0i\0",
                               6),
                   "txt")
                .text,
            "hi");
  // Shift_JIS, as Japanese Windows writes it, saying nothing of it.
  EXPECT_EQ(decode("\x93\xFA\x96\x7B\x8C\xEA", "csv").text, "日本語");
  const auto markdown = decode("\n# Notes\n\nbody", "md");
  EXPECT_EQ(markdown.title, "Notes");
  EXPECT_EQ(markdown.text, "\n# Notes\n\nbody");
}

TEST(PhDocumentCodecs, HtmlByItsNameOrItsBytes) {
  const auto page =
      decode("<html><head><meta charset=\"shift_jis\"><title>\x93\xFA\x96\x7B"
             "</title></head><body><h1>\x8C\xEA</h1><p>text</p></body></html>",
             ".htm");
  EXPECT_EQ(page.title, "日本");
  EXPECT_NE(page.text.find("# 語"), std::string::npos) << page.text;
  EXPECT_NE(page.text.find("text"), std::string::npos) << page.text;
  EXPECT_NE(decode("<!DOCTYPE html><p>x</p>", "").text.find('x'),
            std::string::npos);

  PhDocumentText document;
  std::string error;
  const std::string bytes = "\x01\x02";
  EXPECT_FALSE(PhDecodeDocument(reinterpret_cast<const uint8_t *>(bytes.data()),
                                bytes.size(), document, ".bin", &error));
  EXPECT_NE(error.find("bin"), std::string::npos) << error;
  const auto extensions = PhCodecExtensions("DocumentCodecInterface");
  for (const char *ext : {"txt", "md", "html", "csv"})
    EXPECT_NE(std::ranges::find(extensions, ext), extensions.end()) << ext;
}
