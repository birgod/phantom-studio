#include "font/PhFontSystem.hpp"

#include "core/PhString.hpp"

#include <algorithm>
#include <cstdlib>
#include <initializer_list>
#include <map>
#include <mutex>
#include <string_view>
#include <utility>

#include <fontconfig/fontconfig.h>

#ifdef _WIN32
#include <windows.h>
#endif

namespace {

const char *fcString(FcPattern *pat, const char *object, int idx) {
  FcChar8 *s = nullptr;
  if (FcPatternGetString(pat, object, idx, &s) == FcResultMatch && s)
    return reinterpret_cast<const char *>(s);
  return nullptr;
}

bool isFontFile(const std::string &path) {
  auto dot = path.find_last_of('.');
  if (dot == std::string::npos)
    return false;
  std::string ext = path.substr(dot + 1);
  ext = PhString::toLower(ext);
  return ext == "ttf" || ext == "otf" || ext == "ttc" || ext == "otc";
}

// The user's, in small letters: "ja-jp", or "ja_jp.utf-8".
const std::string &userLanguage() {
  static const std::string language = [] {
    std::string name;
#ifdef _WIN32
    wchar_t wide[LOCALE_NAME_MAX_LENGTH] = {};
    GetUserDefaultLocaleName(wide, LOCALE_NAME_MAX_LENGTH);
    for (const wchar_t *c = wide; *c; ++c)
      name += static_cast<char>(*c);
#else
    for (const char *variable : {"LC_ALL", "LC_CTYPE", "LANG"})
      if (const char *value = std::getenv(variable); name.empty() && value)
        name = value;
#endif
    return PhString::toLower(name);
  }();
  return language;
}

// What the user's language calls the family, or nothing.
std::string localFamilyOf(FcPattern *f, std::string_view family) {
  const std::string_view language =
      std::string_view(userLanguage()).substr(0, 2);
  for (int i = 0; !language.empty(); ++i) {
    const char *name = fcString(f, FC_FAMILY, i);
    const char *of = fcString(f, FC_FAMILYLANG, i);
    if (!name || !of)
      break;
    if (std::string_view(of).starts_with(language))
      return family == name ? std::string() : std::string(name);
  }
  return {};
}

bool isJapanese(FcPattern *f) {
  FcLangSet *languages = nullptr;
  return FcPatternGetLangSet(f, FC_LANG, 0, &languages) == FcResultMatch &&
         FcLangSetHasLang(languages, reinterpret_cast<const FcChar8 *>("ja")) !=
             FcLangDifferentLang;
}

// None for what is no single face: a variable font as a whole, beside its
// named styles.
std::optional<PhFontFaceInfo> faceOf(FcPattern *f) {
  const char *family = fcString(f, FC_FAMILY, 0);
  const char *file = fcString(f, FC_FILE, 0);
  const char *style = fcString(f, FC_STYLE, 0);
  const char *name = fcString(f, FC_POSTSCRIPT_NAME, 0);
  if (!family || !file || !isFontFile(file))
    return std::nullopt;
  int index = 0, slant = FC_SLANT_ROMAN;
  FcPatternGetInteger(f, FC_INDEX, 0, &index);
  FcPatternGetInteger(f, FC_SLANT, 0, &slant);
  double weight = FC_WEIGHT_REGULAR;
  if (FcPatternGetDouble(f, FC_WEIGHT, 0, &weight) != FcResultMatch)
    weight = FC_WEIGHT_REGULAR;
  return PhFontFaceInfo{family,
                        style ? style : "Regular",
                        file,
                        index,
                        name ? name : "",
                        static_cast<int>(FcWeightToOpenTypeDouble(weight)),
                        slant != FC_SLANT_ROMAN,
                        localFamilyOf(f, family),
                        isJapanese(f)};
}

const std::vector<PhFontFaceInfo> &fonts() {
  static std::once_flag once;
  static std::vector<PhFontFaceInfo> cache;
  std::call_once(once, [] {
    if (!FcInit())
      return;
    FcPattern *pat = FcPatternCreate();
    FcObjectSet *os = FcObjectSetBuild(FC_FAMILY, FC_STYLE, FC_FILE, FC_INDEX,
                                       FC_SLANT, FC_WEIGHT, FC_POSTSCRIPT_NAME,
                                       FC_FAMILYLANG, FC_LANG, nullptr);
    FcFontSet *set = FcFontList(nullptr, pat, os);
    if (set) {
      cache.reserve(set->nfont);
      for (int i = 0; i < set->nfont; ++i)
        if (auto face = faceOf(set->fonts[i]))
          cache.push_back(std::move(*face));
      FcFontSetDestroy(set);
    }
    if (os)
      FcObjectSetDestroy(os);
    if (pat)
      FcPatternDestroy(pat);

    std::sort(cache.begin(), cache.end(),
              [](const PhFontFaceInfo &a, const PhFontFaceInfo &b) {
                return a.family != b.family ? a.family < b.family
                                            : a.style < b.style;
              });
  });
  return cache;
}

// "Yu Gothic", "yugothic" and "Yu-Gothic" are one name.
std::string plain(std::string_view name) {
  std::string out;
  for (const char c : name)
    if (c != ' ' && c != '-' && c != '_')
      out += c;
  return PhString::toLower(out);
}

// macOS's own sign for each kind of letter no font has. It says it has them
// all.
bool isLastResort(FcPattern *font) {
  const char *file = fcString(font, FC_FILE, 0);
  return file &&
         std::string_view(file).find("LastResort") != std::string_view::npos;
}

struct Request {
  std::vector<const char *> families;
  int weight = 400;
  bool slanted = false;
  const char *language = nullptr;
  char32_t letter = 0;
};

std::optional<PhFontFaceInfo> match(const Request &request) {
  fonts(); // starts fontconfig
  FcPattern *pat = FcPatternCreate();
  if (!pat)
    return std::nullopt;
  for (const char *family : request.families)
    FcPatternAddString(pat, FC_FAMILY,
                       reinterpret_cast<const FcChar8 *>(family));
  FcPatternAddInteger(pat, FC_WEIGHT, FcWeightFromOpenType(request.weight));
  FcPatternAddInteger(pat, FC_SLANT,
                      request.slanted ? FC_SLANT_ITALIC : FC_SLANT_ROMAN);
  FcPatternAddBool(pat, FC_SCALABLE, FcTrue);
  if (request.language)
    FcPatternAddString(pat, FC_LANG,
                       reinterpret_cast<const FcChar8 *>(request.language));
  if (request.letter)
    if (FcCharSet *letters = FcCharSetCreate()) {
      FcCharSetAddChar(letters, request.letter);
      FcPatternAddCharSet(pat, FC_CHARSET, letters);
      FcCharSetDestroy(letters);
    }
  FcConfigSubstitute(nullptr, pat, FcMatchPattern);
  FcDefaultSubstitute(pat);
  const auto suits = [&](FcPattern *font) {
    FcCharSet *has = nullptr;
    return !request.letter ||
           (!isLastResort(font) &&
            FcPatternGetCharSet(font, FC_CHARSET, 0, &has) == FcResultMatch &&
            FcCharSetHasChar(has, request.letter));
  };
  std::optional<PhFontFaceInfo> found;
  bool isHidden = false; // another one may have the letter
  FcResult result;
  if (FcPattern *best = FcFontMatch(nullptr, pat, &result)) {
    if (suits(best))
      found = faceOf(best);
    else
      isHidden = isLastResort(best);
    FcPatternDestroy(best);
  }
  if (isHidden)
    if (FcFontSet *all = FcFontSort(nullptr, pat, FcFalse, nullptr, &result)) {
      for (int i = 0; i < all->nfont && !found; ++i)
        if (suits(all->fonts[i]))
          found = faceOf(all->fonts[i]);
      FcFontSetDestroy(all);
    }
  FcPatternDestroy(pat);
  return found;
}

// The user's, if it is written with Chinese characters, as fontconfig calls
// it.
const char *sharedLetterLanguage() {
  static const std::string language = [] {
    const std::string &name = userLanguage();
    if (name.starts_with("ko"))
      return std::string("ko");
    if (!name.starts_with("zh"))
      return std::string("ja");
    for (const char *place : {"tw", "hk", "mo", "hant"})
      if (name.find(place) != std::string::npos)
        return std::string("zh-tw");
    return std::string("zh-cn");
  }();
  return language.c_str();
}

} // namespace

namespace PhFontSystem {

const std::vector<PhFontFaceInfo> &listFonts() { return fonts(); }

std::vector<std::string> listFamilies() {
  std::vector<std::string> out;
  for (const PhFontFaceInfo &f : fonts())
    if (out.empty() || out.back() != f.family)
      out.push_back(f.family);
  return out;
}

std::optional<PhFontFaceInfo> faceFor(const std::string &family,
                                      const std::string &style) {
  // Exact (family, style) wins; otherwise prefer the Regular/Book face of the
  // family, else any face of it.
  const PhFontFaceInfo *best = nullptr;
  for (const PhFontFaceInfo &f : fonts()) {
    if (f.family != family)
      continue;
    if (!style.empty() && f.style == style)
      return f;
    bool fReg = f.style == "Regular" || f.style == "Book";
    bool bReg = best && (best->style == "Regular" || best->style == "Book");
    if (!best || (fReg && !bReg))
      best = &f;
  }
  if (best)
    return *best;

  // Fall back to fontconfig matching (honors aliases like "sans-serif").
  std::optional<PhFontFaceInfo> result;
  FcPattern *pat = FcPatternCreate();
  FcPatternAddString(pat, FC_FAMILY,
                     reinterpret_cast<const FcChar8 *>(family.c_str()));
  if (!style.empty())
    FcPatternAddString(pat, FC_STYLE,
                       reinterpret_cast<const FcChar8 *>(style.c_str()));
  FcConfigSubstitute(nullptr, pat, FcMatchPattern);
  FcDefaultSubstitute(pat);
  FcResult res;
  if (FcPattern *match = FcFontMatch(nullptr, pat, &res)) {
    result = faceOf(match);
    FcPatternDestroy(match);
  }
  FcPatternDestroy(pat);
  return result;
}

std::string resolve(const std::string &family, const std::string &style) {
  const auto face = faceFor(family, style);
  return face ? face->file : std::string();
}

int weightOf(std::string_view style) {
  const std::string name = plain(style);
  // The longer names first: "SemiBold" is not "Bold".
  static constexpr std::pair<const char *, int> kNames[] = {
      {"extralight", 200}, {"ultralight", 200}, {"semilight", 350},
      {"demilight", 350},  {"extrabold", 800},  {"ultrabold", 800},
      {"semibold", 600},   {"demibold", 600},   {"thin", 100},
      {"hairline", 100},   {"light", 300},      {"medium", 500},
      {"bold", 700},       {"black", 900},      {"heavy", 900},
      {"demi", 600}};
  for (const auto &[each, weight] : kNames)
    if (name.find(each) != std::string::npos)
      return weight;
  // "W3", as Japanese fonts count.
  if (const size_t at = name.find('w');
      at + 1 < name.size() && name[at + 1] >= '1' && name[at + 1] <= '9')
    return (name[at + 1] - '0') * 100;
  return 400;
}

std::optional<PhFontFaceInfo> find(const std::string &postScriptName,
                                   const std::string &family,
                                   const std::string &style) {
  // As it is written first: "BIZ-UDGothic-Bold" and "BIZUDGothic-Bold" are two
  // fonts.
  if (const std::string name = plain(postScriptName); !name.empty()) {
    const PhFontFaceInfo *alike = nullptr;
    for (const PhFontFaceInfo &f : fonts()) {
      if (f.postScriptName == postScriptName)
        return f;
      if (!alike && plain(f.postScriptName) == name)
        alike = &f;
    }
    if (alike)
      return *alike;
  }
  // A PostScript name is the family and the style: "BIZUDGothic-Bold".
  const size_t dash = postScriptName.rfind('-');
  const std::string from =
      !family.empty() ? family : postScriptName.substr(0, dash);
  const std::string how = style.empty() && dash != std::string::npos
                              ? postScriptName.substr(dash + 1)
                              : style;
  const std::string wanted = plain(how);
  const int weight = weightOf(how);
  const bool slanted = wanted.find("italic") != std::string::npos ||
                       wanted.find("oblique") != std::string::npos;
  const PhFontFaceInfo *best = nullptr;
  int off = 0;
  if (const std::string key = plain(from); !key.empty())
    for (const PhFontFaceInfo &f : fonts()) {
      if (plain(f.family) != key)
        continue;
      if (!wanted.empty() && plain(f.style) == wanted)
        return f;
      const int by =
          std::abs(f.weight - weight) + (f.slanted != slanted ? 1000 : 0);
      if (!best || by < off)
        best = &f, off = by;
    }
  if (best)
    return *best;
  // Plain ones in its place: fontconfig would take any, even one for code.
  return match({{from.c_str(), "Arial", "Helvetica Neue", "Helvetica",
                 "Noto Sans", "DejaVu Sans"},
                weight,
                slanted});
}

std::optional<PhFontFaceInfo> findFor(char32_t letter, int weight) {
  // Those that come with the systems: which of the many that have a letter is
  // the usual one, no font says of itself.
  const std::string_view language = sharedLetterLanguage();
  Request request{{}, weight, false, language.data(), letter};
  if (language == "ja")
    request.families = {"Yu Gothic", "Hiragino Sans", "Noto Sans CJK JP",
                        "Noto Sans JP", "Meiryo"};
  return match(request);
}

} // namespace PhFontSystem
