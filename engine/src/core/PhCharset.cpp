#include "core/PhCharset.hpp"

#include "core/PhString.hpp"

#include <algorithm>
#include <array>
#include <cstdint>
#include <cstring>
#include <vector>

#ifdef PH_PLATFORM_WINDOWS
#ifndef WIN32_LEAN_AND_MEAN
#define WIN32_LEAN_AND_MEAN
#endif
#include <windows.h>
#else
#include <cerrno>

#include <iconv.h>
#endif

namespace {

constexpr std::string_view kReplacement = "\xEF\xBF\xBD"; // U+FFFD

// The length of the UTF-8 character at `at`, or 0 if it is not one.
size_t utf8Length(std::string_view s, size_t at) {
  const auto byte = [&](size_t i) { return static_cast<uint8_t>(s[i]); };
  const uint8_t c = byte(at);
  if (c < 0x80)
    return 1;
  size_t length;
  uint8_t low = 0x80, high = 0xBF; // what the second byte may be
  if (c >= 0xC2 && c <= 0xDF)
    length = 2;
  else if (c >= 0xE0 && c <= 0xEF) {
    length = 3;
    if (c == 0xE0)
      low = 0xA0; // overlong
    else if (c == 0xED)
      high = 0x9F; // surrogates
  } else if (c >= 0xF0 && c <= 0xF4) {
    length = 4;
    if (c == 0xF0)
      low = 0x90; // overlong
    else if (c == 0xF4)
      high = 0x8F; // past U+10FFFF
  } else
    return 0;
  if (at + length > s.size() || byte(at + 1) < low || byte(at + 1) > high)
    return 0;
  for (size_t i = 2; i < length; ++i)
    if ((byte(at + i) & 0xC0) != 0x80)
      return 0;
  return length;
}

bool isAscii(std::string_view s) {
  for (const char c : s)
    if (static_cast<uint8_t>(c) >= 0x80)
      return false;
  return true;
}

enum class Kind { Utf8, Utf16, Utf16Le, Utf16Be, Ascii, Iso2022Jp, Converter };

struct Charset {
  Kind kind = Kind::Converter;
  // iconv's names, tried in turn (macOS's iconv lacks some of glibc's).
  std::vector<const char *> names;
  unsigned codePage = 0;
};

struct Alias {
  std::string_view label;
  Kind kind;
  const char *name;
  const char *fallback;
  unsigned codePage;
};

// The labels mail is seen with. Several are read as the superset that writers
// meant (WHATWG's mapping): Latin-1 as windows-1252, GB2312 as GBK, EUC-KR as
// windows-949.
constexpr Alias kAliases[] = {
    {"utf-8", Kind::Utf8, nullptr, nullptr, 0},
    {"utf8", Kind::Utf8, nullptr, nullptr, 0},
    {"unicode-1-1-utf-8", Kind::Utf8, nullptr, nullptr, 0},
    {"utf-16", Kind::Utf16, nullptr, nullptr, 0},
    {"utf-16le", Kind::Utf16Le, nullptr, nullptr, 0},
    {"utf-16be", Kind::Utf16Be, nullptr, nullptr, 0},
    {"us-ascii", Kind::Ascii, nullptr, nullptr, 0},
    {"ascii", Kind::Ascii, nullptr, nullptr, 0},
    {"ansi_x3.4-1968", Kind::Ascii, nullptr, nullptr, 0},
    {"iso646-us", Kind::Ascii, nullptr, nullptr, 0},
    {"iso-2022-jp", Kind::Iso2022Jp, nullptr, nullptr, 0},
    {"csiso2022jp", Kind::Iso2022Jp, nullptr, nullptr, 0},
    {"iso-2022-jp-ms", Kind::Iso2022Jp, nullptr, nullptr, 0},
    {"cp50220", Kind::Iso2022Jp, nullptr, nullptr, 0},
    {"cp50221", Kind::Iso2022Jp, nullptr, nullptr, 0},
    {"cp50222", Kind::Iso2022Jp, nullptr, nullptr, 0},
    {"shift_jis", Kind::Converter, "CP932", nullptr, 932},
    {"shift-jis", Kind::Converter, "CP932", nullptr, 932},
    {"sjis", Kind::Converter, "CP932", nullptr, 932},
    {"x-sjis", Kind::Converter, "CP932", nullptr, 932},
    {"ms_kanji", Kind::Converter, "CP932", nullptr, 932},
    {"csshiftjis", Kind::Converter, "CP932", nullptr, 932},
    {"windows-31j", Kind::Converter, "CP932", nullptr, 932},
    {"cp932", Kind::Converter, "CP932", nullptr, 932},
    {"ms932", Kind::Converter, "CP932", nullptr, 932},
    {"euc-jp", Kind::Converter, "EUC-JP-MS", "EUC-JP", 20932},
    {"x-euc-jp", Kind::Converter, "EUC-JP-MS", "EUC-JP", 20932},
    {"eucjp-ms", Kind::Converter, "EUC-JP-MS", "EUC-JP", 20932},
    {"cseucpkdfmtjapanese", Kind::Converter, "EUC-JP-MS", "EUC-JP", 20932},
    {"iso-8859-1", Kind::Converter, "WINDOWS-1252", nullptr, 1252},
    {"iso8859-1", Kind::Converter, "WINDOWS-1252", nullptr, 1252},
    {"iso_8859-1", Kind::Converter, "WINDOWS-1252", nullptr, 1252},
    {"latin1", Kind::Converter, "WINDOWS-1252", nullptr, 1252},
    {"l1", Kind::Converter, "WINDOWS-1252", nullptr, 1252},
    {"cp819", Kind::Converter, "WINDOWS-1252", nullptr, 1252},
    {"x-cp1252", Kind::Converter, "WINDOWS-1252", nullptr, 1252},
    {"gb2312", Kind::Converter, "GBK", "CP936", 936},
    {"csgb2312", Kind::Converter, "GBK", "CP936", 936},
    {"gbk", Kind::Converter, "GBK", "CP936", 936},
    {"x-gbk", Kind::Converter, "GBK", "CP936", 936},
    {"cp936", Kind::Converter, "GBK", "CP936", 936},
    {"euc-cn", Kind::Converter, "GBK", "CP936", 936},
    {"gb18030", Kind::Converter, "GB18030", nullptr, 54936},
    {"big5", Kind::Converter, "CP950", "BIG5", 950},
    {"cn-big5", Kind::Converter, "CP950", "BIG5", 950},
    {"x-x-big5", Kind::Converter, "CP950", "BIG5", 950},
    {"cp950", Kind::Converter, "CP950", "BIG5", 950},
    {"big5-hkscs", Kind::Converter, "BIG5-HKSCS", "CP950", 950},
    {"euc-kr", Kind::Converter, "CP949", "EUC-KR", 949},
    {"cseuckr", Kind::Converter, "CP949", "EUC-KR", 949},
    {"ks_c_5601-1987", Kind::Converter, "CP949", "EUC-KR", 949},
    {"ks_c_5601-1989", Kind::Converter, "CP949", "EUC-KR", 949},
    {"ksc5601", Kind::Converter, "CP949", "EUC-KR", 949},
    {"cp949", Kind::Converter, "CP949", "EUC-KR", 949},
    {"windows-949", Kind::Converter, "CP949", "EUC-KR", 949},
    {"koi8-r", Kind::Converter, "KOI8-R", nullptr, 20866},
    {"koi8-u", Kind::Converter, "KOI8-U", nullptr, 21866},
    {"tis-620", Kind::Converter, "CP874", "TIS-620", 874},
    {"windows-874", Kind::Converter, "CP874", "TIS-620", 874},
    {"iso-8859-11", Kind::Converter, "CP874", "TIS-620", 874},
    {"macintosh", Kind::Converter, "MACINTOSH", nullptr, 10000},
    {"x-mac-roman", Kind::Converter, "MACINTOSH", nullptr, 10000},
};

std::optional<Charset> lookUp(std::string_view label) {
  std::string name = PhString::toLower(PhString::trim(label));
  if (name.size() >= 2 && name.front() == '"' && name.back() == '"')
    name = name.substr(1, name.size() - 2);
  if (name.empty())
    return Charset{Kind::Ascii, {}, 0};
  for (const auto &alias : kAliases)
    if (alias.label == name) {
      Charset charset{alias.kind, {}, alias.codePage};
      if (alias.name)
        charset.names.push_back(alias.name);
      if (alias.fallback)
        charset.names.push_back(alias.fallback);
      return charset;
    }

  // Families named by number: iso-8859-2..16, windows-1250..1258.
  for (const auto &[prefix, alternative] :
       std::array<std::pair<std::string_view, std::string_view>, 2>{
           {{"iso-8859-", "iso8859-"}, {"windows-125", "cp125"}}}) {
    std::string_view rest;
    if (name.starts_with(prefix))
      rest = std::string_view(name).substr(prefix.size());
    else if (name.starts_with(alternative))
      rest = std::string_view(name).substr(alternative.size());
    else
      continue;
    // "iso-8859-8-i" is Hebrew in logical order: the same bytes.
    if (rest.ends_with("-i"))
      rest.remove_suffix(2);
    int number = 0;
    for (const char c : rest) {
      if (c < '0' || c > '9')
        return std::nullopt;
      number = number * 10 + (c - '0');
    }
    if (rest.empty())
      return std::nullopt;
    const bool iso = prefix.front() == 'i';
    if (iso ? (number < 2 || number > 16 || number == 12) : number > 8)
      return std::nullopt;
    static const std::array<std::string, 16> isoNames = [] {
      std::array<std::string, 16> names;
      for (int i = 0; i < 16; ++i)
        names[i] = "ISO-8859-" + std::to_string(i + 1);
      return names;
    }();
    static const std::array<std::string, 9> windowsNames = [] {
      std::array<std::string, 9> names;
      for (int i = 0; i < 9; ++i)
        names[i] = "WINDOWS-125" + std::to_string(i);
      return names;
    }();
    return iso ? Charset{Kind::Converter,
                         {isoNames[number - 1].c_str()},
                         static_cast<unsigned>(28590 + number)}
               : Charset{Kind::Converter,
                         {windowsNames[number].c_str()},
                         static_cast<unsigned>(1250 + number)};
  }
  return std::nullopt;
}

#ifdef PH_PLATFORM_WINDOWS

std::optional<std::string> convert(std::string_view bytes,
                                   const Charset &charset) {
  if (charset.codePage == 0)
    return std::nullopt;
  if (bytes.empty())
    return std::string();
  // Without MB_ERR_INVALID_CHARS a byte that is not a character becomes
  // U+FFFD, as everywhere else here.
  const int wide =
      MultiByteToWideChar(charset.codePage, 0, bytes.data(),
                          static_cast<int>(bytes.size()), nullptr, 0);
  if (wide <= 0)
    return std::nullopt;
  std::wstring text(static_cast<size_t>(wide), L'\0');
  MultiByteToWideChar(charset.codePage, 0, bytes.data(),
                      static_cast<int>(bytes.size()), text.data(), wide);
  // ⚠️ Windows reads CP932's lone 0xA0 and 0xFD-0xFF, which are no
  // characters, as U+F8F0-U+F8F3 (private use) rather than U+FFFD.
  if (charset.codePage == 932)
    std::ranges::replace_if(
        text, [](wchar_t c) { return c >= 0xF8F0 && c <= 0xF8F3; }, L'\xFFFD');
  const int length = WideCharToMultiByte(CP_UTF8, 0, text.data(), wide, nullptr,
                                         0, nullptr, nullptr);
  std::string out(static_cast<size_t>(length), '\0');
  WideCharToMultiByte(CP_UTF8, 0, text.data(), wide, out.data(), length,
                      nullptr, nullptr);
  return out;
}

#else

std::optional<std::string> convert(std::string_view bytes,
                                   const Charset &charset) {
  iconv_t converter = reinterpret_cast<iconv_t>(-1);
  for (const char *name : charset.names)
    if ((converter = iconv_open("UTF-8", name)) !=
        reinterpret_cast<iconv_t>(-1))
      break;
  if (converter == reinterpret_cast<iconv_t>(-1))
    return std::nullopt;

  std::string out;
  out.reserve(bytes.size() * 3 / 2 + 16);
  // iconv's input is not const on every platform.
  std::string input(bytes);
  char *in = input.data();
  size_t inLeft = input.size();
  char buffer[4096];
  while (inLeft > 0) {
    char *next = buffer;
    size_t outLeft = sizeof(buffer);
    const size_t result = iconv(converter, &in, &inLeft, &next, &outLeft);
    out.append(buffer, static_cast<size_t>(next - buffer));
    if (result != static_cast<size_t>(-1))
      continue;
    if (errno == E2BIG)
      continue;
    // EILSEQ: a byte that is not a character here; EINVAL: the text ends in
    // the middle of one.
    out += kReplacement;
    if (errno == EINVAL)
      break;
    ++in;
    --inLeft;
    iconv(converter, nullptr, nullptr, nullptr, nullptr);
  }
  iconv_close(converter);
  return out;
}

#endif

// JIS X 0208 row and cell to the CP932 bytes for it. Rows 89-92 land on the
// NEC-selected IBM extensions (0xED, 0xEE), as Windows' CP50220 has them.
void jisToCp932(uint8_t j1, uint8_t j2, std::string &out) {
  const uint8_t s1 =
      static_cast<uint8_t>(((j1 + 1) >> 1) + (j1 <= 0x5E ? 0x70 : 0xB0));
  uint8_t s2;
  if (j1 & 1)
    s2 = static_cast<uint8_t>(j2 + (j2 >= 0x60 ? 0x20 : 0x1F));
  else
    s2 = static_cast<uint8_t>(j2 + 0x7E);
  out.push_back(static_cast<char>(s1));
  out.push_back(static_cast<char>(s2));
}

// ISO-2022-JP (RFC 1468) with what Windows lets into it (CP50220/50221):
// half-width katakana by ESC ( I or SO/SI, and the NEC and IBM characters in
// the two-byte set. The two-byte runs go through CP932.
std::string fromIso2022Jp(std::string_view bytes) {
  static const Charset cp932{Kind::Converter, {"CP932"}, 932};
  enum class Set { Ascii, TwoByte, Katakana, Unknown };
  Set set = Set::Ascii;
  bool shifted = false; // SO: katakana until SI
  std::string out;
  std::string run; // CP932 bytes not converted yet

  const auto flush = [&] {
    if (run.empty())
      return;
    const auto text = convert(run, cp932);
    out += text ? *text : std::string(kReplacement);
    run.clear();
  };

  for (size_t i = 0; i < bytes.size(); ++i) {
    const auto c = static_cast<uint8_t>(bytes[i]);
    if (c == 0x1B) {
      const std::string_view rest = bytes.substr(i + 1);
      const auto escape = [&](std::string_view sequence, Set next) {
        if (!rest.starts_with(sequence))
          return false;
        set = next;
        i += sequence.size();
        return true;
      };
      if (escape("(B", Set::Ascii) || escape("(J", Set::Ascii) ||
          escape("(H", Set::Ascii) || escape("$B", Set::TwoByte) ||
          escape("$@", Set::TwoByte) || escape("(I", Set::Katakana) ||
          escape("$(D", Set::Unknown) || escape("$A", Set::Unknown) ||
          escape("$(C", Set::Unknown))
        continue;
      // JIS X 0208-1990 announces itself before ESC $ B.
      if (rest.starts_with("&@")) {
        i += 2;
        continue;
      }
      flush();
      out += kReplacement;
      continue;
    }
    if (c == 0x0E) {
      shifted = true;
      continue;
    }
    if (c == 0x0F) {
      shifted = false;
      continue;
    }
    if (c == '\r' || c == '\n') {
      // A line ends the two-byte set even where its writer forgot to.
      flush();
      set = Set::Ascii;
      shifted = false;
      out.push_back(static_cast<char>(c));
      continue;
    }
    if (shifted || set == Set::Katakana) {
      if (c >= 0x21 && c <= 0x5F) {
        run.push_back(static_cast<char>(c + 0x80));
        continue;
      }
    } else if (set == Set::TwoByte || set == Set::Unknown) {
      if (c >= 0x21 && c <= 0x7E && i + 1 < bytes.size()) {
        const auto c2 = static_cast<uint8_t>(bytes[i + 1]);
        if (c2 >= 0x21 && c2 <= 0x7E) {
          ++i;
          if (set == Set::TwoByte)
            jisToCp932(c, c2, run);
          else {
            flush();
            out += kReplacement;
          }
          continue;
        }
      }
    }
    flush();
    if (c < 0x80)
      out.push_back(static_cast<char>(c));
    else
      out += kReplacement;
  }
  flush();
  return out;
}

// Read here, not by the OS: iconv's "UTF-16" and Windows' code pages
// disagree on the byte order without a mark. Without one it is big-endian
// (RFC 2781).
std::string fromUtf16(std::string_view bytes, bool bigEndian) {
  if (bytes.starts_with("\xFE\xFF") || bytes.starts_with("\xFF\xFE")) {
    bigEndian = bytes[0] == '\xFE';
    bytes.remove_prefix(2);
  }
  const auto unit = [&](size_t at) {
    const auto a = static_cast<uint8_t>(bytes[at]);
    const auto b = static_cast<uint8_t>(bytes[at + 1]);
    return static_cast<uint32_t>(bigEndian ? (a << 8) | b : (b << 8) | a);
  };
  std::string out;
  out.reserve(bytes.size() * 3 / 2);
  for (size_t at = 0; at + 1 < bytes.size(); at += 2) {
    uint32_t code = unit(at);
    if (code >= 0xD800 && code <= 0xDBFF && at + 3 < bytes.size() &&
        unit(at + 2) >= 0xDC00 && unit(at + 2) <= 0xDFFF) {
      code = 0x10000 + ((code - 0xD800) << 10) + (unit(at + 2) - 0xDC00);
      at += 2;
    } else if (code >= 0xD800 && code <= 0xDFFF) {
      out += kReplacement;
      continue;
    }
    if (code < 0x80) {
      out.push_back(static_cast<char>(code));
    } else if (code < 0x800) {
      out.push_back(static_cast<char>(0xC0 | (code >> 6)));
      out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else if (code < 0x10000) {
      out.push_back(static_cast<char>(0xE0 | (code >> 12)));
      out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    } else {
      out.push_back(static_cast<char>(0xF0 | (code >> 18)));
      out.push_back(static_cast<char>(0x80 | ((code >> 12) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | ((code >> 6) & 0x3F)));
      out.push_back(static_cast<char>(0x80 | (code & 0x3F)));
    }
  }
  if (bytes.size() % 2)
    out += kReplacement;
  return out;
}

} // namespace

bool phIsValidUtf8(std::string_view bytes) {
  for (size_t i = 0; i < bytes.size();) {
    const size_t length = utf8Length(bytes, i);
    if (length == 0)
      return false;
    i += length;
  }
  return true;
}

std::string phValidUtf8(std::string_view bytes) {
  std::string out;
  out.reserve(bytes.size());
  for (size_t i = 0; i < bytes.size();) {
    const size_t length = utf8Length(bytes, i);
    if (length == 0) {
      out += kReplacement;
      ++i;
    } else {
      out.append(bytes.substr(i, length));
      i += length;
    }
  }
  return out;
}

std::optional<std::string> phToUtf8(std::string_view bytes,
                                    std::string_view charset) {
  const auto found = lookUp(charset);
  if (!found)
    return std::nullopt;
  switch (found->kind) {
  case Kind::Utf8:
    return phValidUtf8(bytes);
  case Kind::Utf16:
  case Kind::Utf16Be:
    return fromUtf16(bytes, true);
  case Kind::Utf16Le:
    return fromUtf16(bytes, false);
  case Kind::Ascii:
    // Mislabelled 8-bit text: UTF-8 if it reads as UTF-8, else what Windows
    // would have written.
    if (isAscii(bytes) || phIsValidUtf8(bytes))
      return std::string(bytes);
    return convert(bytes, Charset{Kind::Converter, {"WINDOWS-1252"}, 1252});
  case Kind::Iso2022Jp:
    // Seven bits by definition: eight-bit text under this label is UTF-8
    // from a writer that kept the label.
    if (!isAscii(bytes) && phIsValidUtf8(bytes))
      return std::string(bytes);
    return fromIso2022Jp(bytes);
  case Kind::Converter:
    if (isAscii(bytes))
      return std::string(bytes);
    return convert(bytes, *found);
  }
  return std::nullopt;
}
