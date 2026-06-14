#include "PhFontSystem.hpp"

#include <fontconfig/fontconfig.h>

#include <algorithm>
#include <cctype>
#include <mutex>

#ifndef _WIN32
#include <cstdio>
#include <cstdlib>
#include <unistd.h>
#endif

namespace {

// Silence fontconfig's noisy stderr (the bundled version doesn't understand the
// host's newer fonts.conf) for the duration of one scope. Functional errors are
// still detected via return values, not stderr.
struct StderrSilencer {
#ifndef _WIN32
  int saved = -1;
  StderrSilencer() {
    fflush(stderr);
    saved = dup(STDERR_FILENO);
    if (FILE *n = std::freopen("/dev/null", "w", stderr); !n && saved != -1) {
    }
  }
  ~StderrSilencer() {
    if (saved != -1) {
      fflush(stderr);
      dup2(saved, STDERR_FILENO);
      close(saved);
    }
  }
#endif
};

} // namespace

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
  std::transform(ext.begin(), ext.end(), ext.begin(),
                 [](unsigned char c) { return std::tolower(c); });
  return ext == "ttf" || ext == "otf" || ext == "ttc" || ext == "otc";
}

const std::vector<PhFontFaceInfo> &fonts() {
  static std::once_flag once;
  static std::vector<PhFontFaceInfo> cache;
  std::call_once(once, [] {
    StderrSilencer silence; // fontconfig version-skew chatter
    if (!FcInit())
      return;
    FcPattern *pat = FcPatternCreate();
    FcObjectSet *os =
        FcObjectSetBuild(FC_FAMILY, FC_STYLE, FC_FILE, nullptr);
    FcFontSet *set = FcFontList(nullptr, pat, os);
    if (set) {
      cache.reserve(set->nfont);
      for (int i = 0; i < set->nfont; ++i) {
        FcPattern *f = set->fonts[i];
        const char *family = fcString(f, FC_FAMILY, 0);
        const char *file = fcString(f, FC_FILE, 0);
        const char *style = fcString(f, FC_STYLE, 0);
        if (!family || !file || !isFontFile(file))
          continue;
        cache.push_back({family, style ? style : "Regular", file});
      }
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

} // namespace

namespace PhFontSystem {

void initialize() {
#ifdef __linux__
  // The bundled fontconfig bakes in a sysconfdir that lacks fonts.conf; point
  // it at the host config so installed fonts are found.
  if (!std::getenv("FONTCONFIG_PATH") &&
      access("/etc/fonts/fonts.conf", R_OK) == 0)
    setenv("FONTCONFIG_PATH", "/etc/fonts", 0);
#endif
  StderrSilencer silence; // swallow the one-time version-skew parse warnings
  FcInit();               // subsequent FcInit() calls reuse this config silently
}

const std::vector<PhFontFaceInfo> &listFonts() { return fonts(); }

std::vector<std::string> listFamilies() {
  std::vector<std::string> out;
  for (const PhFontFaceInfo &f : fonts())
    if (out.empty() || out.back() != f.family)
      out.push_back(f.family);
  return out;
}

std::string resolve(const std::string &family, const std::string &style) {
  // Exact (family, style) wins; otherwise prefer the Regular/Book face of the
  // family, else any face of it.
  const PhFontFaceInfo *best = nullptr;
  for (const PhFontFaceInfo &f : fonts()) {
    if (f.family != family)
      continue;
    if (!style.empty() && f.style == style)
      return f.file;
    bool fReg = f.style == "Regular" || f.style == "Book";
    bool bReg = best && (best->style == "Regular" || best->style == "Book");
    if (!best || (fReg && !bReg))
      best = &f;
  }
  if (best)
    return best->file;

  // Fall back to fontconfig matching (honors aliases like "sans-serif").
  StderrSilencer silence;
  std::string result;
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
    if (const char *file = fcString(match, FC_FILE, 0))
      if (isFontFile(file))
        result = file;
    FcPatternDestroy(match);
  }
  FcPatternDestroy(pat);
  return result;
}

} // namespace PhFontSystem
