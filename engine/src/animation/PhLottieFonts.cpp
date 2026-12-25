#include "animation/PhLottieFonts.hpp"

#include "animation/PhLottieFontReader.hpp"
#include "core/PhLog.hpp"
#include "font/PhFontLibrary.hpp" // FreeType
#include "font/PhFontSystem.hpp"
#include "os/PhFile.hpp"

#include FT_OUTLINE_H

#include <algorithm>
#include <cstdint>
#include <map>
#include <memory>
#include <mutex>
#include <optional>
#include <string_view>
#include <utility>
#include <vector>

namespace {

using Bytes = std::vector<uint8_t>;
// What ThorVG is given in place of a font that is installed: this, the face's
// number and its file.
constexpr std::string_view kInstalled = "PhInstalledFont:";
// The number of the face a glyph is of, above its own in it.
constexpr int kFaceShift = 24;

class Face {
public:
  static std::shared_ptr<Face> open(std::shared_ptr<const Bytes> bytes,
                                    int index) {
    if (!bytes || bytes->empty())
      return nullptr;
    FT_Face made = nullptr;
    auto &library = PhFontLibrary::instance();
    static const End end; // before the library, which is older
    std::lock_guard lock(library.mutex());
    if (FT_New_Memory_Face(library.handle(), bytes->data(),
                           static_cast<FT_Long>(bytes->size()), index,
                           &made) != 0)
      return nullptr;
    if (!FT_IS_SCALABLE(made) || made->units_per_EM == 0) {
      FT_Done_Face(made);
      return nullptr;
    }
    return std::shared_ptr<Face>(new Face(std::move(bytes), made));
  }
  ~Face() {
    if (_isOver)
      return; // it is gone with the library
    std::lock_guard lock(PhFontLibrary::instance().mutex());
    FT_Done_Face(_face);
  }
  Face(const Face &) = delete;
  Face &operator=(const Face &) = delete;

  FT_Face operator->() const { return _face; }
  FT_Face get() const { return _face; }
  uint32_t glyphOf(uint32_t letter) const {
    return FT_Get_Char_Index(_face, letter);
  }

private:
  Face(std::shared_ptr<const Bytes> bytes, FT_Face face)
      : _bytes(std::move(bytes)), _face(face) {}
  std::shared_ptr<const Bytes> _bytes;
  FT_Face _face;

  // ThorVG lets go of what a file brought along only as the process ends, when
  // the library may be gone.
  struct End {
    ~End() { _isOver = true; }
  };
  static inline bool _isOver = false;
};

// Of the whole process, and until its end: ThorVG keeps what it has loaded.
struct Fonts {
  // Taken before the library's, and held while any glyph is read.
  std::mutex mutex;
  std::map<std::string, std::weak_ptr<const Bytes>> files;
  std::map<std::pair<std::string, int>, std::shared_ptr<Face>> faces;
  // Those that had a letter another font had not, by weight: 400 or 700.
  std::map<int, std::vector<std::shared_ptr<Face>>> spares;
  std::map<std::pair<uint32_t, int>, int> spareOf; // of a letter; -1: none
  // Descriptions as files give them, and the font each came to.
  struct Chosen {
    std::string name;
    bool slanted = false;
  };
  std::map<std::string, std::optional<Chosen>> chosen;
  std::map<std::string, std::string> loaded; // names, and what was handed over

  std::shared_ptr<Face> face(const std::string &file, int index) {
    auto &made = faces[{file, index}];
    if (made)
      return made;
    auto bytes = files[file].lock();
    if (!bytes) {
      PhFile from(file);
      if (from.open(PhFile::ReadOnly))
        bytes = std::make_shared<const Bytes>(from.readAllBytes());
      files[file] = bytes;
    }
    return made = Face::open(std::move(bytes), index);
  }

  // The number in spares[bold], or -1.
  int spare(uint32_t letter, int bold) {
    const auto [at, isNew] = spareOf.try_emplace({letter, bold}, -1);
    if (!isNew)
      return at->second;
    auto &all = spares[bold];
    // One that is in use already goes before the best one: a word is not to be
    // set in two fonts for no reason.
    for (size_t i = 0; i < all.size(); ++i)
      if (all[i]->glyphOf(letter))
        return at->second = static_cast<int>(i);
    const auto found = PhFontSystem::findFor(letter, bold);
    const auto made = found ? face(found->file, found->index) : nullptr;
    if (!made || !made->glyphOf(letter) || all.size() >= 100)
      return -1;
    all.push_back(made);
    return at->second = static_cast<int>(all.size()) - 1;
  }
};

Fonts &fonts() {
  static auto *all = new Fonts; // not destroyed: ThorVG's fonts use it
  return *all;
}

// A glyph as a path of ThorVG's: Y down, in the units of the font it is for.
struct PathSink {
  tvg::RenderPath &path;
  float scale;
  FT_Vector last{0, 0};
  bool open = false;

  tvg::Point at(double x, double y) const {
    return {static_cast<float>(x) * scale, static_cast<float>(-y) * scale};
  }
  tvg::Point at(const FT_Vector *p) const {
    return at(static_cast<double>(p->x), static_cast<double>(p->y));
  }
  void close() {
    if (std::exchange(open, false))
      path.close();
  }
  static int moveTo(const FT_Vector *to, void *user) {
    auto &sink = *static_cast<PathSink *>(user);
    sink.close();
    sink.path.moveTo(sink.at(to));
    sink.open = true;
    sink.last = *to;
    return 0;
  }
  static int lineTo(const FT_Vector *to, void *user) {
    auto &sink = *static_cast<PathSink *>(user);
    sink.path.lineTo(sink.at(to));
    sink.last = *to;
    return 0;
  }
  static int conicTo(const FT_Vector *handle, const FT_Vector *to, void *user) {
    auto &sink = *static_cast<PathSink *>(user);
    const auto part = [&](const FT_Vector &end) {
      return sink.at((end.x + 2.0 * handle->x) / 3.0,
                     (end.y + 2.0 * handle->y) / 3.0);
    };
    sink.path.cubicTo(part(sink.last), part(*to), sink.at(to));
    sink.last = *to;
    return 0;
  }
  static int cubicTo(const FT_Vector *a, const FT_Vector *b,
                     const FT_Vector *to, void *user) {
    auto &sink = *static_cast<PathSink *>(user);
    sink.path.cubicTo(sink.at(a), sink.at(b), sink.at(to));
    sink.last = *to;
    return 0;
  }
};

// Nothing is to be seen of these, whether a font has them or not.
bool isInvisible(uint32_t letter) {
  return letter < 0x20 || (letter >= 0x7f && letter < 0xa0) || letter == 0xad ||
         (letter >= 0x200b && letter <= 0x200f) ||
         (letter >= 0x2028 && letter <= 0x202e) ||
         (letter >= 0x2060 && letter <= 0x2064) || letter == 0xfeff ||
         (letter >= 0xfe00 && letter <= 0xfe0f) ||
         (letter >= 0xe0000 && letter <= 0xe0fff);
}

class Font final : public PhLottieFont {
public:
  explicit Font(std::shared_ptr<Face> face) : _face(std::move(face)) {}

  static SfntReader *make(const uint8_t *data, uint32_t size) {
    const std::string_view text(reinterpret_cast<const char *>(data), size);
    Fonts &all = fonts();
    std::lock_guard lock(all.mutex);
    std::shared_ptr<Face> face;
    if (text.starts_with(kInstalled)) {
      const auto rest = text.substr(kInstalled.size());
      const size_t end = rest.find(':');
      if (end == std::string_view::npos)
        return nullptr;
      face = all.face(std::string(rest.substr(end + 1)),
                      std::atoi(std::string(rest.substr(0, end)).c_str()));
    } else {
      face = Face::open(std::make_shared<const Bytes>(data, data + size), 0);
    }
    return face ? phMakeLottieFontReader(new Font(std::move(face))) : nullptr;
  }

  bool header(tvg::TextMetrics &line, uint16_t &unitsPerEm) override {
    const Face &face = *_face;
    unitsPerEm = face->units_per_EM;
    line.ascent = face->ascender;
    line.descent = face->descender;
    line.linegap = static_cast<float>(
        std::max(face->height - (face->ascender - face->descender), 0));
    line.advance = line.ascent - line.descent + line.linegap;
    return line.advance > 0.0f && line.ascent > 0.0f;
  }

  bool positioning(uint32_t left, uint32_t right, tvg::Point &out) override {
    if ((left | right) >> kFaceShift || !FT_HAS_KERNING(_face->get()))
      return false;
    std::lock_guard lock(fonts().mutex);
    FT_Vector by;
    if (FT_Get_Kerning(_face->get(), left, right, FT_KERNING_UNSCALED, &by))
      return false;
    out.x += static_cast<float>(by.x);
    return true;
  }

  bool convert(SfntGlyph &glyph, uint32_t letter, uint16_t unitsPerEm,
               tvg::RenderPath &path) override {
    if (isInvisible(letter))
      return false;
    Fonts &all = fonts();
    std::lock_guard lock(all.mutex);
    const Face *from = _face.get();
    uint32_t number = 0;
    glyph.idx = from->glyphOf(letter);
    if (!glyph.idx) {
      const int bold = (*_face)->style_flags & FT_STYLE_FLAG_BOLD ? 700 : 400;
      // Without any, the font's own sign for a letter it has not.
      if (const int i = all.spare(letter, bold); i >= 0) {
        from = all.spares[bold][static_cast<size_t>(i)].get();
        number = static_cast<uint32_t>(i) + 1;
        glyph.idx = from->glyphOf(letter);
      }
    }
    if (FT_Load_Glyph(from->get(), glyph.idx, FT_LOAD_NO_SCALE) != 0)
      return false;
    glyph.idx |= number << kFaceShift;
    const float scale = static_cast<float>(unitsPerEm) / (*from)->units_per_EM;
    const FT_GlyphSlot slot = (*from)->glyph;
    const FT_Glyph_Metrics &m = slot->metrics;
    glyph.advance = static_cast<float>(m.horiAdvance) * scale;
    glyph.lsb = static_cast<float>(m.horiBearingX) * scale;
    glyph.bbox.min = {glyph.lsb,
                      static_cast<float>(m.horiBearingY - m.height) * scale};
    glyph.bbox.max = {glyph.lsb + static_cast<float>(m.width) * scale,
                      static_cast<float>(m.horiBearingY) * scale};
    if (slot->format != FT_GLYPH_FORMAT_OUTLINE)
      return true; // a picture of one: an emoji
    PathSink sink{path, scale};
    FT_Outline_Funcs funcs{};
    funcs.move_to = PathSink::moveTo;
    funcs.line_to = PathSink::lineTo;
    funcs.conic_to = PathSink::conicTo;
    funcs.cubic_to = PathSink::cubicTo;
    if (FT_Outline_Decompose(&slot->outline, &funcs, &sink) != 0)
      path.clear();
    else
      sink.close();
    return true;
  }

private:
  std::shared_ptr<Face> _face;
};

// Under the mutex: what to call an installed face, loaded if it was not yet.
// Empty if it cannot be read.
std::string load(Fonts &all, const std::string &file, int index) {
  const std::string name = std::to_string(index) + ":" + file;
  return all.loaded.contains(name) || all.face(file, index) ? name
                                                            : std::string();
}

bool use(tvg::Text &text, const std::string &name) {
  if (name.empty())
    return false;
  if (text.font(name.c_str()) == tvg::Result::Success)
    return true;
  Fonts &all = fonts();
  const std::string *data = nullptr;
  {
    std::lock_guard lock(all.mutex);
    const auto [at, isNew] =
        all.loaded.try_emplace(name, std::string(kInstalled) + name);
    data = &at->second; // of a map: it stays where it is
  }
  // ThorVG calls Font::make, which takes the mutex. If two threads come here
  // at once it is loaded twice, and the first one is used.
  return tvg::Text::load(name.c_str(), data->data(),
                         static_cast<uint32_t>(data->size()), "ttf",
                         false) == tvg::Result::Success &&
         text.font(name.c_str()) == tvg::Result::Success;
}

} // namespace

namespace PhLottieFonts {

void install() { SfntReader::make = Font::make; }

bool setFont(tvg::Text &text, const std::string &description) {
  Fonts &all = fonts();
  std::optional<Fonts::Chosen> chosen;
  {
    std::lock_guard lock(all.mutex);
    const auto [at, isNew] = all.chosen.try_emplace(description);
    if (isNew) {
      std::string part[3]; // name, family, style
      size_t from = 0;
      for (std::string &each : part) {
        const size_t end =
            std::min(description.find('\n', from), description.size());
        each = description.substr(from, end - from);
        from = std::min(end + 1, description.size());
      }
      const auto info = PhFontSystem::find(part[0], part[1], part[2]);
      if (info)
        if (const auto name = load(all, info->file, info->index);
            !name.empty()) {
          const bool wanted =
              (part[0] + part[2]).find("Italic") != std::string::npos ||
              (part[0] + part[2]).find("Oblique") != std::string::npos;
          at->second = Fonts::Chosen{name, wanted && !info->slanted};
          PH_LOG_DEBUG("Lottie: \"{}\" is set in {} {}", part[0], info->family,
                       info->style);
        }
      if (!at->second)
        PH_LOG_WARN("Lottie: no font for \"{}\"", part[0]);
    }
    chosen = at->second;
  }
  if (!chosen || !use(text, chosen->name))
    return false;
  if (chosen->slanted)
    text.italic();
  return true;
}

bool setFontFile(tvg::Text &text, const std::string &path) {
  std::string name;
  {
    Fonts &all = fonts();
    std::lock_guard lock(all.mutex);
    name = load(all, path, 0);
  }
  return use(text, name);
}

} // namespace PhLottieFonts
