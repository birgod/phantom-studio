#include "network/PhMimeMessage.hpp"

#include <algorithm>
#include <string>

#include <gtest/gtest.h>

namespace {

std::vector<std::string> linesOf(const std::string &text) {
  std::vector<std::string> lines;
  size_t start = 0;
  while (start < text.size()) {
    size_t end = text.find("\r\n", start);
    if (end == std::string::npos)
      end = text.size();
    lines.push_back(text.substr(start, end - start));
    start = end + 2;
  }
  return lines;
}

std::string headPart(const std::string &message) {
  return message.substr(0, message.find("\r\n\r\n"));
}

PhMailMessage sample() {
  PhMailMessage message;
  message.from = {"ロビーの受付", "lobby@example.com"};
  message.to = {{"Taro Yamada", "taro@example.jp"}, {"", "hanako@example.jp"}};
  message.cc = {{"Office, Tokyo", "office@example.jp"}};
  message.bcc = {{"", "archive@example.com"}};
  message.replyTo = {{"", "desk@example.com"}};
  message.subject = "ご来場ありがとうございました — Thank you for visiting the "
                    "exhibition today, we hope to see you again";
  message.text = "Hello,\n\nこんにちは。展示の写真を添付します。\n"
                 "A line with = and trailing space \n.\n";
  message.html = "<p>Hello, <b>こんにちは</b></p><img src=\"cid:photo1\">";
  message.attachments.push_back({"展示の写真.jpg", "image/jpeg",
                                 std::string("\xFF\xD8\xFF\x00\x01\x02", 6),
                                 ""});
  message.attachments.push_back({"photo.png", "image/png",
                                 std::string("\x89PNG\r\n\x1A\n", 8),
                                 "photo1"});
  message.inReplyTo = "earlier@example.jp";
  message.references = {"first@example.jp", "earlier@example.jp"};
  message.date = 1796558400;
  return message;
}

} // namespace

TEST(PhMimeMessage, AWrittenMessageReadsBackTheSame) {
  const PhMailMessage original = sample();
  const std::string raw = phWriteMime(original);
  const PhMailMessage read = phReadMime(raw);

  EXPECT_EQ(read.from, original.from);
  EXPECT_EQ(read.to, original.to);
  EXPECT_EQ(read.cc, original.cc);
  EXPECT_EQ(read.replyTo, original.replyTo);
  EXPECT_EQ(read.subject, original.subject);
  EXPECT_EQ(read.text, original.text);
  EXPECT_EQ(read.html, original.html);
  EXPECT_EQ(read.inReplyTo, original.inReplyTo);
  EXPECT_EQ(read.references, original.references);
  EXPECT_EQ(read.date, original.date);
  EXPECT_FALSE(read.messageId.empty());
  EXPECT_NE(read.messageId.find("@example.com"), std::string::npos);

  ASSERT_EQ(read.attachments.size(), 2u);
  const auto byName = [&](const std::string &name) {
    return std::ranges::find(read.attachments, name, &PhMailAttachment::name);
  };
  const auto photo = byName("展示の写真.jpg");
  ASSERT_NE(photo, read.attachments.end());
  EXPECT_EQ(photo->contentType, "image/jpeg");
  EXPECT_EQ(photo->data, original.attachments[0].data);
  EXPECT_TRUE(photo->contentId.empty());
  const auto inlined = byName("photo.png");
  ASSERT_NE(inlined, read.attachments.end());
  EXPECT_EQ(inlined->contentId, "photo1");
  EXPECT_EQ(inlined->data, original.attachments[1].data);
}

// SMTP carries seven bits and lines of at most 998 characters; headers are
// kept near 78.
TEST(PhMimeMessage, AWrittenMessageIsSevenBitWithShortLines) {
  const std::string raw = phWriteMime(sample());
  for (const char c : raw)
    ASSERT_LT(static_cast<unsigned char>(c), 0x80);
  for (const auto &line : linesOf(headPart(raw)))
    EXPECT_LE(line.size(), 90u) << line;
  for (const auto &line : linesOf(raw))
    EXPECT_LE(line.size(), 998u);
  EXPECT_EQ(raw.find('\n'), raw.find("\r\n") + 1); // CRLF, not bare LF
}

TEST(PhMimeMessage, BlindCopiesAreNotWritten) {
  const std::string raw = phWriteMime(sample());
  EXPECT_EQ(raw.find("archive@example.com"), std::string::npos);
  EXPECT_EQ(raw.find("Bcc:"), std::string::npos);
}

// A subject or a name from a graph or a model must not add headers: a line
// break in one would let it write "Bcc:" or a second body.
TEST(PhMimeMessage, AValueCannotAddHeaders) {
  PhMailMessage message;
  message.from = {"Lobby\r\nBcc: evil@example.org", "lobby@example.com"};
  message.to = {{"", "a@example.com>\r\nBcc: evil@example.org"}};
  message.subject = "Hi\r\nBcc: evil@example.org\r\n\r\nInjected body";
  message.headers = {{"X-Tag\r\nBcc", "evil@example.org"},
                     {"X-Note", "ok\nBcc: evil@example.org"},
                     {"Content-Type", "text/html"}};
  message.text = "Body";
  const std::string raw = phWriteMime(message);
  for (const auto &line : linesOf(headPart(raw)))
    EXPECT_FALSE(line.starts_with("Bcc")) << line;
  const PhMailMessage read = phReadMime(raw);
  EXPECT_EQ(read.header("Bcc"), "");
  EXPECT_EQ(read.text, "Body");
  EXPECT_EQ(read.subject.find('\n'), std::string::npos);
  EXPECT_EQ(read.header("Content-Type").find("text/html"), std::string::npos);
}

TEST(PhMimeMessage, AJapaneseMailInIso2022JpIsRead) {
  const std::string raw =
      "Return-Path: <yamada@example.jp>\r\n"
      "From: =?ISO-2022-JP?B?GyRCOzNFRBsoQg==?= <yamada@example.jp>\r\n"
      "To: lobby@example.com\r\n"
      "Subject: =?ISO-2022-JP?B?GyRCMnE1RCROJCpDTiRpJDsbKEI=?=\r\n"
      "Date: Sun, 6 Dec 2026 21:00:00 +0900\r\n"
      "Message-ID: <abc.123@mail.example.jp>\r\n"
      "MIME-Version: 1.0\r\n"
      "Content-Type: text/plain; charset=ISO-2022-JP\r\n"
      "Content-Transfer-Encoding: 7bit\r\n"
      "\r\n"
      "\x1B\x24\x42\x32\x71\x35\x44\x24\x4F\x1B\x28\x42\x31\x30\x1B\x24\x42"
      "\x3B\x7E\x24\x2B\x24\x69\x24\x47\x24\x39\x21\x23\x1B\x28\x42\r\n";
  const PhMailMessage read = phReadMime(raw);
  EXPECT_EQ(read.from.name, "山田");
  EXPECT_EQ(read.from.address, "yamada@example.jp");
  EXPECT_EQ(read.subject, "会議のお知らせ");
  EXPECT_EQ(read.text, "会議は10時からです。\n");
  EXPECT_EQ(read.messageId, "abc.123@mail.example.jp");
  EXPECT_EQ(read.date, 1796558400);
  EXPECT_EQ(read.header("return-path"), "<yamada@example.jp>");
}

TEST(PhMimeMessage, EncodedWordsAreReadAsWritersCutThem) {
  // A character cut between two words, the space between them not text.
  EXPECT_EQ(phDecodeMailHeader("=?UTF-8?B?44E=?= =?UTF-8?B?guOBhA==?="),
            "あい");
  EXPECT_EQ(phDecodeMailHeader("=?iso-8859-1?Q?caf=E9_au_lait?="),
            "café au lait");
  EXPECT_EQ(phDecodeMailHeader("Re: =?UTF-8?B?5Lit5p2R?= san"), "Re: 中村 san");
  EXPECT_EQ(phDecodeMailHeader("=?UTF-8*ja?B?5Lit5p2R?="), "中村");
  // Not an encoded word: left as it is.
  EXPECT_EQ(phDecodeMailHeader("a =?broken"), "a =?broken");
  EXPECT_EQ(phDecodeMailHeader("plain"), "plain");
}

TEST(PhMimeMessage, AMultipartMailWithAnAttachmentIsTakenApart) {
  const std::string raw =
      "From: sender@example.com\n"
      "To: lobby@example.com\n"
      "Subject: Report\n"
      "Content-Type: multipart/mixed; boundary=\"outer\"\n"
      "\n"
      "This is a multi-part message in MIME format.\n"
      "--outer\n"
      "Content-Type: multipart/alternative; boundary=inner\n"
      "\n"
      "--inner\n"
      "Content-Type: text/plain; charset=utf-8\n"
      "Content-Transfer-Encoding: quoted-printable\n"
      "\n"
      "Caf=C3=A9 opens at 9=\n"
      " today.\n"
      "--inner\n"
      "Content-Type: text/html; charset=utf-8\n"
      "Content-Transfer-Encoding: base64\n"
      "\n"
      "PHA+Q2Fmw6k8L3A+\n"
      "--inner--\n"
      "--outer\n"
      "Content-Type: text/plain; name=\"ignored.txt\"\n"
      "Content-Disposition: attachment;\n"
      " filename*0*=UTF-8''%E6%97%A5;\n"
      " filename*1*=%E6%9C%AC.txt\n"
      "Content-Transfer-Encoding: base64\n"
      "\n"
      "aGVsbG8=\n"
      "--outer--\n"
      "epilogue\n";
  const PhMailMessage read = phReadMime(raw);
  EXPECT_EQ(read.subject, "Report");
  EXPECT_EQ(read.text, "Café opens at 9 today.");
  EXPECT_EQ(read.html, "<p>Café</p>");
  ASSERT_EQ(read.attachments.size(), 1u);
  EXPECT_EQ(read.attachments[0].name, "日本.txt");
  EXPECT_EQ(read.attachments[0].data, "hello");
  EXPECT_EQ(read.attachments[0].contentType, "text/plain");
}

TEST(PhMimeMessage, AnHtmlOnlyMailGetsItsText) {
  const std::string raw =
      "Subject: News\r\n"
      "Content-Type: text/html; charset=\"windows-1252\"\r\n"
      "\r\n"
      "<html><head><style>p { color: red }</style><title>T</title></head>"
      "<body><h1>Today</h1><p>Doors open&nbsp;at 9 &amp; close at 5.</p>"
      "<ul><li>One</li><li>Two</li></ul><p>\x93Quoted\x94 &#x1F600;</p>"
      "<script>alert(1)</script></body></html>\r\n";
  const PhMailMessage read = phReadMime(raw);
  EXPECT_EQ(read.text,
            "Today\n\nDoors open at 9 & close at 5.\n\n- One\n- Two\n\n"
            "“Quoted” 😀");
}

TEST(PhMimeMessage, FlowedTextIsJoined) {
  const std::string raw = "Content-Type: text/plain; charset=utf-8; "
                          "format=flowed; delsp=yes\r\n"
                          "\r\n"
                          "A paragraph that \r\n"
                          "goes on.\r\n"
                          " From the start\r\n"
                          "-- \r\n"
                          "Sig\r\n";
  EXPECT_EQ(phReadMime(raw).text, "A paragraph thatgoes on.\nFrom the start\n"
                                  "-- \nSig\n");
  const std::string kept = "Content-Type: text/plain; format=flowed\r\n"
                           "\r\n"
                           "one \r\n"
                           "two\r\n";
  EXPECT_EQ(phReadMime(kept).text, "one two\n");
}

TEST(PhMimeMessage, AddressListsAreRead) {
  const auto addresses = phParseMailAddresses(
      "\"Yamada, Taro\" <taro@example.jp>, bee@example.com (Bee), "
      "Team: c@example.com, d@example.com;, =?UTF-8?B?5Lit5p2R?= "
      "<n@example.jp>, <bare@example.com>");
  ASSERT_EQ(addresses.size(), 6u);
  EXPECT_EQ(addresses[0], (PhMailAddress{"Yamada, Taro", "taro@example.jp"}));
  EXPECT_EQ(addresses[1], (PhMailAddress{"Bee", "bee@example.com"}));
  EXPECT_EQ(addresses[2], (PhMailAddress{"", "c@example.com"}));
  EXPECT_EQ(addresses[3], (PhMailAddress{"", "d@example.com"}));
  EXPECT_EQ(addresses[4], (PhMailAddress{"中村", "n@example.jp"}));
  EXPECT_EQ(addresses[5], (PhMailAddress{"", "bare@example.com"}));
}

TEST(PhMimeMessage, AddressesThatCanBeSentToAreTold) {
  EXPECT_TRUE(phIsMailAddress("lobby@example.com"));
  EXPECT_TRUE(phIsMailAddress("a.b+tag@sub.example.co.jp"));
  EXPECT_TRUE(phIsMailAddress("test@localhost"));
  EXPECT_FALSE(phIsMailAddress("lobby"));
  EXPECT_FALSE(phIsMailAddress("@example.com"));
  EXPECT_FALSE(phIsMailAddress("a@b@example.com"));
  EXPECT_FALSE(phIsMailAddress("a b@example.com"));
  EXPECT_FALSE(phIsMailAddress("a@example.com>\r\nRCPT TO:<b@example.com"));
  EXPECT_FALSE(phIsMailAddress("a@nodot"));
}

TEST(PhMimeMessage, DatesAreWrittenAndRead) {
  EXPECT_EQ(phFormatMailDate(0), "Thu, 01 Jan 1970 00:00:00 +0000");
  EXPECT_EQ(phFormatMailDate(1796558400), "Sun, 06 Dec 2026 12:00:00 +0000");
  EXPECT_EQ(phParseMailDate("Sun, 06 Dec 2026 12:00:00 +0000"), 1796558400);
  EXPECT_EQ(phParseMailDate("6 Dec 2026 21:00:00 +0900 (JST)"), 1796558400);
  EXPECT_EQ(phParseMailDate("Sun, 6 Dec 26 07:00 EST"), 1796558400);
  EXPECT_EQ(phParseMailDate("not a date"), 0);
}

TEST(PhMimeMessage, HeadersNotInAsciiAreEncodedAndShortOnesAreNot) {
  EXPECT_EQ(phEncodeMailHeader("Hello"), "Hello");
  EXPECT_EQ(phEncodeMailHeader("中村"), "=?UTF-8?B?5Lit5p2R?=");
  EXPECT_EQ(phEncodeMailHeader("a\r\nb"), "a  b");
  // Text that looks like an encoded word is encoded, so it reads back as
  // written.
  EXPECT_EQ(phDecodeMailHeader(phEncodeMailHeader("=?x?B?y?=")), "=?x?B?y?=");
}
