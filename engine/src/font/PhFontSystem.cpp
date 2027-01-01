#include "font/PhFontSystem.hpp"

#include "core/PhSnapshot.hpp"
#include "core/PhString.hpp"
#include "os/PhFilePath.hpp"

#include <algorithm>
#include <atomic>
#include <cstdlib>
#include <filesystem>
#include <initializer_list>
#include <iterator>
#include <map>
#include <memory>
#include <mutex>
#include <shared_mutex>
#include <string_view>
#include <system_error>
#include <tuple>
#include <utility>

#include <fontconfig/fontconfig.h>

#ifdef _WIN32
#include <windows.h>
#endif

using namespace std::string_view_literals;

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

// By a few letters: fontconfig says so (FC_LANG) only of a font without a gap
// among the two thousand in everyday use, and many a Japanese one has some.
// Korean fonts have kana as well, but not the mark for a long vowel, nor this
// form of the kanji.
bool isJapanese(FcPattern *f) {
  FcCharSet *has = nullptr;
  return FcPatternGetCharSet(f, FC_CHARSET, 0, &has) == FcResultMatch &&
         std::ranges::all_of(U"あアー亜"sv, [has](char32_t letter) {
           return FcCharSetHasChar(has, letter) == FcTrue;
         });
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

using Fonts = std::vector<PhFontFaceInfo>;

// The folders fontconfig looks in, those in them too, and when something was
// last put into each or taken out: a time of its own for one that is not there,
// as the user's own is until the first font is installed for them alone.
using Places = std::map<std::string, std::filesystem::file_time_type>;

Places placesNow() {
  Places places;
  FcStrList *folders = FcConfigGetFontDirs(nullptr);
  if (!folders)
    return places;
  while (const FcChar8 *folder = FcStrListNext(folders)) {
    const std::string path = reinterpret_cast<const char *>(folder);
    std::error_code ec;
    const auto changed =
        std::filesystem::last_write_time(PhFilePath::fromUtf8(path), ec);
    places[path] = ec ? std::filesystem::file_time_type::min() : changed;
  }
  FcStrListDone(folders);
  return places;
}

std::shared_ptr<const Fonts> readFonts() {
  auto read = std::make_shared<Fonts>();
  FcPattern *pat = FcPatternCreate();
  FcObjectSet *os = FcObjectSetBuild(FC_FAMILY, FC_STYLE, FC_FILE, FC_INDEX,
                                     FC_SLANT, FC_WEIGHT, FC_POSTSCRIPT_NAME,
                                     FC_FAMILYLANG, FC_CHARSET, nullptr);
  if (FcFontSet *set = FcFontList(nullptr, pat, os)) {
    read->reserve(set->nfont);
    for (int i = 0; i < set->nfont; ++i)
      if (auto face = faceOf(set->fonts[i]))
        read->push_back(std::move(*face));
    FcFontSetDestroy(set);
  }
  if (os)
    FcObjectSetDestroy(os);
  if (pat)
    FcPatternDestroy(pat);
  std::ranges::sort(*read, {}, [](const PhFontFaceInfo &font) {
    return std::tie(font.family, font.style, font.file, font.index);
  });
  return read;
}

struct Installed {
  PhSnapshot<Fonts> fonts; // null until they are first asked for
  std::mutex reading;      // held for as long as it takes, unlike the above
  Places places;           // as they were when the fonts were read
  std::atomic<uint64_t> revision{0};
  std::shared_mutex use; // of fontconfig, which is without fonts meanwhile
};
Installed &installed() {
  static Installed all;
  return all;
}

std::shared_ptr<const Fonts> fonts() {
  Installed &all = installed();
  if (auto known = all.fonts.get())
    return known;
  std::lock_guard lock(all.reading);
  if (auto known = all.fonts.get())
    return known;
  std::shared_ptr<const Fonts> read = std::make_shared<Fonts>();
  if (FcInit()) {
    all.places = placesNow();
    read = readFonts();
  }
  all.fonts.set(read);
  return read;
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
  std::shared_lock use(installed().use);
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

// What stands in for a family that is not installed, or that is only a kind of
// font. Where fontconfig is the system's own it knows better; elsewhere nobody
// told it, and it would take any, an old one with serifs for "sans-serif".
std::vector<const char *> usualFor([[maybe_unused]] std::string_view family) {
#if defined(_WIN32) || defined(__APPLE__)
  const std::string kind = plain(family);
  if (kind == "serif")
    return {"Times New Roman", "Times"};
  if (kind == "monospace")
    return {"Consolas", "Menlo", "Courier New"};
  return {"Segoe UI", "Helvetica Neue", "Helvetica", "Arial"};
#else
  return {};
#endif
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

std::vector<PhFontFaceInfo> listFonts() { return *fonts(); }

bool refresh() {
  const auto before = fonts();
  Installed &all = installed();
  std::lock_guard lock(all.reading);
  Places now = placesNow();
  if (now == all.places)
    return false;
  {
    std::unique_lock use(all.use);
    FcConfig *config = FcInitLoadConfig();
    if (!config)
      return false;
    // Lets go of the notes fontconfig has of each folder: on Windows, a file
    // that is in use is not replaced.
    FcConfigSetCurrent(nullptr);
    // It goes by whole seconds, and would take those notes for good if another
    // font came within the one they were made in.
    for (const auto &[path, changed] : now)
      if (const auto was = all.places.find(path);
          changed != std::filesystem::file_time_type::min() &&
          (was == all.places.end() || was->second != changed))
        if (FcCache *notes =
                FcDirCacheRead(reinterpret_cast<const FcChar8 *>(path.c_str()),
                               FcTrue, config))
          FcDirCacheUnload(notes);
    FcConfigSetCurrent(config); // reads the fonts
    FcConfigDestroy(config);
  }
  // As they were before they were read, but for folders that are new: what
  // comes meanwhile is then seen the next time.
  Places after = placesNow();
  for (auto &[path, changed] : after)
    if (const auto known = now.find(path); known != now.end())
      changed = known->second;
  all.places = std::move(after);
  auto read = readFonts();
  const bool isOther = *read != *before;
  all.fonts.set(std::move(read));
  if (isOther)
    ++all.revision;
  return isOther;
}

uint64_t revision() { return installed().revision; }

std::vector<std::string> listFamilies() {
  std::vector<std::string> out;
  const auto all = fonts();
  for (const PhFontFaceInfo &f : *all)
    if (out.empty() || out.back() != f.family)
      out.push_back(f.family);
  return out;
}

std::optional<PhFontFaceInfo> faceFor(const std::string &family,
                                      const std::string &style) {
  // Exact (family, style) wins; otherwise prefer the Regular/Book face of the
  // family, else any face of it.
  const auto all = fonts();
  const PhFontFaceInfo *best = nullptr;
  for (const PhFontFaceInfo &f : *all) {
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
  std::shared_lock use(installed().use);
  FcPattern *pat = FcPatternCreate();
  FcPatternAddString(pat, FC_FAMILY,
                     reinterpret_cast<const FcChar8 *>(family.c_str()));
  for (const char *usual : usualFor(family))
    FcPatternAddString(pat, FC_FAMILY,
                       reinterpret_cast<const FcChar8 *>(usual));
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
  const auto all = fonts();
  // As it is written first: "BIZ-UDGothic-Bold" and "BIZUDGothic-Bold" are two
  // fonts.
  if (const std::string name = plain(postScriptName); !name.empty()) {
    const PhFontFaceInfo *alike = nullptr;
    for (const PhFontFaceInfo &f : *all) {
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
    for (const PhFontFaceInfo &f : *all) {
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

std::optional<PhFontFaceInfo> findFor(char32_t letter, int weight,
                                      bool hasSerifs) {
  // Those that come with the systems: which of the many that have a letter is
  // the usual one, no font says of itself.
  Request request{{}, weight, false, nullptr, letter};
  std::vector<const char *> serifs, others;
  // The letters of the West are as wide as Chinese ones in a font for those,
  // and signs are not.
  const bool isEastern = letter >= 0x2190 || letter == U'※';
  if (!isEastern) {
    serifs = {"Times New Roman", "Noto Serif", "DejaVu Serif"};
    others = {"Segoe UI", "Helvetica Neue", "Arial", "Noto Sans",
              "DejaVu Sans"};
  } else {
    const std::string_view language = sharedLetterLanguage();
    request.language = language.data();
    if (language == "ja") {
      serifs = {"Yu Mincho", "Hiragino Mincho ProN", "Noto Serif CJK JP",
                "Noto Serif JP", "MS Mincho"};
      others = {"Yu Gothic", "Hiragino Sans", "Noto Sans CJK JP",
                "Noto Sans JP", "Meiryo"};
    }
  }
  if (hasSerifs)
    request.families = std::move(serifs);
  std::ranges::copy(others, std::back_inserter(request.families));
  return match(request);
}

} // namespace PhFontSystem
