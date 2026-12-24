#include "codec/vector/PhSvg.hpp"

#include "core/PhImage.hpp"
#include "core/PhString.hpp"

#include <algorithm>
#include <array>
#include <cmath>
#include <cstdlib>
#include <cstring>
#include <format>
#include <map>
#include <optional>
#include <set>
#include <sstream>
#include <unordered_map>

#include <pugixml.hpp>

#define NANOSVG_IMPLEMENTATION
#define NANOSVG_ALL_COLOR_KEYWORDS
#include <nanosvg/nanosvg.h>
#define NANOSVGRAST_IMPLEMENTATION
#include <nanosvg/nanosvgrast.h>

namespace PhSvg {

namespace {

// nanosvg reads shapes, their paints and transforms, but knows no classes, no
// <use> and no currentColor, and draws what is only there to clip by. So the
// document is put into a form without them first.

constexpr size_t kMostBytes = 64 * 1024 * 1024;
// Copies of copies of copies grow without end.
constexpr size_t kMostCopied = 200000;
constexpr int kMostNested = 16;

std::string_view localName(const pugi::xml_node &node) {
  std::string_view name = node.name();
  if (const size_t colon = name.find(':'); colon != name.npos)
    name.remove_prefix(colon + 1);
  return name;
}

std::string_view trimmed(std::string_view text) {
  const size_t first = text.find_first_not_of(" \t\r\n");
  if (first == text.npos)
    return {};
  return text.substr(first, text.find_last_not_of(" \t\r\n") - first + 1);
}

std::vector<std::string_view> parts(std::string_view text, char separator) {
  std::vector<std::string_view> result;
  while (true) {
    const size_t at = text.find(separator);
    if (const auto part = trimmed(text.substr(0, at)); !part.empty())
      result.push_back(part);
    if (at == text.npos)
      return result;
    text.remove_prefix(at + 1);
  }
}

// A property and its value.
std::pair<std::string_view, std::string_view>
declaration(std::string_view text) {
  const size_t colon = text.find(':');
  if (colon == text.npos)
    return {};
  std::string_view value = text.substr(colon + 1);
  if (const size_t mark = value.find('!'); mark != value.npos)
    value = value.substr(0, mark);
  return {trimmed(text.substr(0, colon)), trimmed(value)};
}

// ── Style sheets ─────────────────────────────────────────────────────────────

struct Rule {
  // Of one element: its tag, classes and id. Nothing about what it is in.
  std::string tag, id;
  std::vector<std::string> classes;
  int weight = 0;
  std::string style;

  bool fits(const pugi::xml_node &node,
            const std::vector<std::string_view> &has) const {
    return (tag.empty() || tag == localName(node)) &&
           (id.empty() || id == node.attribute("id").value()) &&
           std::ranges::all_of(classes, [&](const std::string &each) {
             return std::ranges::find(has, each) != has.end();
           });
  }
};

void readSheet(std::string text, std::vector<Rule> &rules) {
  for (size_t at; (at = text.find("/*")) != text.npos;) {
    const size_t end = text.find("*/", at + 2);
    text.erase(at, end == text.npos ? text.npos : end + 2 - at);
  }
  std::string_view rest = text;
  while (true) {
    const size_t open = rest.find('{');
    if (open == rest.npos)
      return;
    std::string_view selectors = rest.substr(0, open);
    size_t close = open + 1;
    for (int depth = 1; close < rest.size(); ++close) {
      depth += rest[close] == '{' ? 1 : rest[close] == '}' ? -1 : 0;
      if (depth == 0)
        break;
    }
    const std::string_view body = rest.substr(open + 1, close - open - 1);
    rest.remove_prefix(std::min(close + 1, rest.size()));
    // A statement on its own (@charset "...";) may stand before it.
    if (const size_t end = selectors.rfind(';'); end != selectors.npos)
      selectors.remove_prefix(end + 1);
    // One for a print, a screen of some size, an animation, a font.
    if (trimmed(selectors).starts_with('@'))
      continue;
    for (const std::string_view selector : parts(selectors, ',')) {
      if (selector.find_first_of(" \t\r\n>+~[:") != selector.npos)
        continue;
      Rule rule;
      for (size_t from = 0; from < selector.size();) {
        const size_t to =
            std::min(selector.find_first_of(".#", from + 1), selector.size());
        const std::string word(selector.substr(from, to - from));
        if (word[0] == '.') {
          rule.classes.push_back(word.substr(1));
          rule.weight += 10;
        } else if (word[0] == '#') {
          rule.id = word.substr(1);
          rule.weight += 100;
        } else if (word != "*") {
          rule.tag = word;
          rule.weight += 1;
        }
        from = to;
      }
      rule.style = body;
      rules.push_back(std::move(rule));
    }
  }
}

// ── The document without what nanosvg does not know ──────────────────────────

class Preparation {
public:
  explicit Preparation(pugi::xml_document &document) : _document(document) {}

  // False when there is no <svg> in it.
  bool run() {
    pugi::xml_node root;
    for (pugi::xml_node node : _document.children())
      if (node.type() == pugi::node_element && localName(node) == "svg")
        root = node;
    if (!root)
      return false;
    tidy(root);
    _page = pageOf(root);
    std::ranges::stable_sort(_rules, {}, &Rule::weight);
    style(root);
    leaveOut(root);
    size_t left = kMostCopied;
    expand(root, 0, left);
    // Where the copies are now, for that is where it is from.
    color(root, "black");
    for (const auto &[id, node] : _gradients)
      complete(node);
    prune(root);
    // Alone, or what stands beside it is taken for a part of it.
    root.set_name("svg");
    return true;
  }
  std::vector<std::string> leftOut() const {
    return {_leftOut.begin(), _leftOut.end()};
  }

private:
  // Names without their prefix, the sheets read, and who has which id.
  void tidy(pugi::xml_node node, int depth = 0) {
    // Deeper than anybody nests, and what follows goes down by recursion.
    if (depth > 256) {
      node.remove_children();
      return;
    }
    for (pugi::xml_node child = node.first_child(); child;) {
      const pugi::xml_node next = child.next_sibling();
      if (child.type() == pugi::node_element) {
        const std::string name(localName(child));
        child.set_name(name.c_str());
        if (name == "style") {
          std::string text;
          for (const pugi::xml_node &part : child.children())
            text += part.value();
          readSheet(std::move(text), _rules);
          node.remove_child(child);
        } else {
          if (const auto id = child.attribute("id")) {
            _byId.try_emplace(id.value(), child);
            if (name == "linearGradient" || name == "radialGradient")
              _gradients.try_emplace(id.value(), child);
          }
          tidy(child, depth + 1);
        }
      }
      child = next;
    }
  }

  // What a sheet says of an element goes between its attributes and its own
  // style, and all of it into attributes, where the later wins.
  void style(pugi::xml_node node) {
    const std::string classes = node.attribute("class").value();
    const auto has = parts(classes, ' ');
    std::string text;
    for (const Rule &rule : _rules)
      if (rule.fits(node, has))
        text += rule.style + ";";
    text += node.attribute("style").value();
    node.remove_attribute("style");
    node.remove_attribute("class");
    for (const std::string_view part : parts(text, ';')) {
      const auto [name, value] = declaration(part);
      if (name.empty())
        continue;
      const std::string key(name);
      node.remove_attribute(key.c_str());
      node.append_attribute(key.c_str()) = std::string(value).c_str();
    }

    for (pugi::xml_node child : node.children())
      if (child.type() == pugi::node_element)
        style(child);
  }

  // Of what url(#id) names.
  static std::string idIn(std::string_view text) {
    const size_t from = text.find('#');
    return std::string(
        from == text.npos
            ? ""
            : text.substr(from + 1,
                          text.find_first_of("\"')", from) - from - 1));
  }

  // What is not done to what is drawn. But a mask that fades all alike, as
  // Cairo writes an opacity, is one.
  void leaveOut(pugi::xml_node node) {
    if (const auto used = node.attribute("mask");
        used && std::string_view(used.value()) != "none") {
      const auto found = _byId.find(idIn(used.value()));
      const float even = found == _byId.end() ? -1.0f : evenMask(found->second);
      if (even >= 0.0f) {
        const float own = number(node, "opacity", 1.0f);
        node.remove_attribute("opacity");
        node.append_attribute("opacity") =
            std::format("{}", own * even).c_str();
      } else {
        _leftOut.insert("masks");
      }
    }
    for (const auto &[name, what] :
         {std::pair{"clip-path", "clipping"}, std::pair{"filter", "filters"}})
      if (const auto used = node.attribute(name);
          used && std::string_view(used.value()) != "none")
        _leftOut.insert(what);
    for (pugi::xml_node child : node.children()) {
      const std::string_view name = child.name();
      if (child.type() == pugi::node_element && name != "mask" &&
          name != "clipPath" && name != "pattern" && name != "filter")
        leaveOut(child);
    }
  }

  // How much a mask leaves of everything on the page, or -1 where it is not
  // the same everywhere: one shape over all of it, whose opacity counts (a
  // filter that makes it so) or its white.
  float evenMask(pugi::xml_node node) const {
    float opacity = 1.0f;
    bool byOpacity = false;
    for (int i = 0; i < kMostNested; ++i) {
      pugi::xml_node only;
      for (const pugi::xml_node &child : node.children())
        if (child.type() == pugi::node_element) {
          if (only)
            return -1.0f;
          only = child;
        }
      if (!only || only.attribute("transform") || only.attribute("mask") ||
          only.attribute("clip-path"))
        return -1.0f;
      node = only;
      opacity *= number(node, "opacity", 1.0f);
      byOpacity |= static_cast<bool>(node.attribute("filter"));
      if (const std::string_view name = node.name(); name == "rect") {
        const auto over = [&](const char *side, float whole) {
          const std::string_view text = node.attribute(side).value();
          return text == "100%" || number(node, side, 0.0f) >= whole;
        };
        if (number(node, "x", 0.0f) > 0.0f || number(node, "y", 0.0f) > 0.0f ||
            !over("width", _page[0]) || !over("height", _page[1]))
          return -1.0f;
        break;
      } else if (name == "path") {
        // The same rectangle, as a tool that shortens files writes it.
        const std::string_view line = node.attribute("d").value();
        const std::string width = std::format("{}", _page[0]),
                          height = std::format("{}", _page[1]);
        if (line != "M0 0h" + width + "v" + height + "H0z" &&
            line != "M0 0h" + width + "v" + height + "H0V0z")
          return -1.0f;
        break;
      } else if (name != "g") {
        return -1.0f;
      }
    }
    opacity *= number(node, "fill-opacity", 1.0f);
    const std::string fill = node.attribute("fill").value();
    if (!byOpacity && fill != "#fff" && fill != "#ffffff" && fill != "white")
      return -1.0f;
    return std::clamp(opacity, 0.0f, 1.0f);
  }

  void color(pugi::xml_node node, const std::string &inherited) {
    std::string current = inherited;
    if (const auto own = node.attribute("color");
        own && std::string_view(own.value()) != "inherit" &&
        !PhString::equalsIgnoreCase(own.value(), "currentColor"))
      current = own.value();
    for (const char *name : {"fill", "stroke", "stop-color"})
      if (auto paint = node.attribute(name)) {
        if (PhString::equalsIgnoreCase(paint.value(), "currentColor"))
          paint = current.c_str();
        else if (std::string_view(paint.value()) == "transparent")
          paint = "none";
        else if (std::string_view(paint.value()) == "inherit")
          node.remove_attribute(paint);
      }
    if (std::string_view(node.attribute("visibility").value()) == "hidden")
      node.append_attribute("display") = "none";
    for (pugi::xml_node child : node.children())
      if (child.type() == pugi::node_element)
        color(child, current);
  }

  // A gradient with what it takes from another, and with its places as shares
  // of the shape in the one form nanosvg takes them in: per cent.
  void complete(pugi::xml_node gradient) {
    pugi::xml_node from = gradient;
    for (int i = 0; i < kMostNested; ++i) {
      const char *link = from.attribute("href")
                             ? from.attribute("href").value()
                             : from.attribute("xlink:href").value();
      const auto next = _gradients.find(link[0] == '#' ? link + 1 : "");
      if (next == _gradients.end() || next->second == gradient)
        break;
      from = next->second;
      for (const char *name :
           {"gradientUnits", "gradientTransform", "spreadMethod", "x1", "y1",
            "x2", "y2", "cx", "cy", "r", "fx", "fy"})
        if (const auto value = from.attribute(name);
            value && !gradient.attribute(name))
          gradient.append_attribute(name) = value.value();
      if (!gradient.child("stop"))
        for (const pugi::xml_node &stop : from.children("stop"))
          gradient.append_copy(stop);
    }
    if (std::string_view(gradient.attribute("gradientUnits").value()) ==
        "userSpaceOnUse")
      return;
    for (const char *name :
         {"x1", "y1", "x2", "y2", "cx", "cy", "r", "fx", "fy"})
      if (auto place = gradient.attribute(name);
          place && !std::string_view(place.value()).ends_with('%'))
        place = std::format("{}%", place.as_float() * 100.0f).c_str();
  }

  static float number(const pugi::xml_node &node, const char *name,
                      float otherwise) {
    const auto attribute = node.attribute(name);
    return attribute ? attribute.as_float(otherwise) : otherwise;
  }

  // Its viewBox; none wide where there is none.
  static std::array<float, 4> viewOf(const pugi::xml_node &node) {
    std::array<float, 4> view{};
    std::string box = node.attribute("viewBox").value();
    std::ranges::replace(box, ',', ' ');
    std::istringstream numbers(box);
    numbers.imbue(std::locale::classic());
    if (!(numbers >> view[0] >> view[1] >> view[2] >> view[3]) ||
        view[2] <= 0.0f || view[3] <= 0.0f)
      return {};
    return view;
  }
  static std::array<float, 2> pageOf(const pugi::xml_node &root) {
    if (const auto view = viewOf(root); view[2] > 0.0f)
      return {view[2], view[3]};
    return {number(root, "width", 0.0f), number(root, "height", 0.0f)};
  }

  // A <symbol> or an <svg> within as a group, its view fitted into the size.
  static void asGroup(pugi::xml_node node, float width, float height) {
    const auto view = viewOf(node);
    node.set_name("g");
    if (view[2] <= 0.0f)
      return;
    const float scale = width > 0.0f && height > 0.0f
                            ? std::min(width / view[2], height / view[3])
                            : 1.0f;
    const float x = width > 0.0f ? (width - view[2] * scale) * 0.5f : 0.0f;
    const float y = height > 0.0f ? (height - view[3] * scale) * 0.5f : 0.0f;
    node.remove_attribute("transform");
    node.append_attribute("transform") =
        std::format("translate({} {}) scale({}) translate({} {})", x, y, scale,
                    -view[0], -view[1])
            .c_str();
  }

  static size_t countOf(const pugi::xml_node &node) {
    size_t count = 1;
    for (const pugi::xml_node &child : node.children())
      count += countOf(child);
    return count;
  }

  // Puts a copy of what a <use> names in its place.
  void expand(pugi::xml_node node, int depth, size_t &left) {
    for (pugi::xml_node child = node.first_child(); child;
         child = child.next_sibling()) {
      if (child.type() != pugi::node_element)
        continue;
      const std::string_view name = child.name();
      if (name == "defs" || name == "symbol")
        continue;
      if (name == "svg") {
        const float x = number(child, "x", 0.0f), y = number(child, "y", 0.0f);
        const float width = number(child, "width", 0.0f);
        const float height = number(child, "height", 0.0f);
        asGroup(child, width, height);
        pugi::xml_node outer = node.insert_child_before("g", child);
        outer.append_attribute("transform") =
            std::format("translate({} {})", x, y).c_str();
        outer.append_move(child);
        child = outer;
      } else if (name == "use") {
        const char *link = child.attribute("href")
                               ? child.attribute("href").value()
                               : child.attribute("xlink:href").value();
        const auto found = _byId.find(link[0] == '#' ? link + 1 : "");
        const float x = number(child, "x", 0.0f), y = number(child, "y", 0.0f);
        const float width = number(child, "width", 0.0f);
        const float height = number(child, "height", 0.0f);
        const std::string transform = std::format(
            "{} translate({} {})", child.attribute("transform").value(), x, y);
        for (const char *own :
             {"x", "y", "width", "height", "href", "xlink:href", "transform"})
          child.remove_attribute(own);
        child.set_name("g");
        child.append_attribute("transform") = transform.c_str();
        if (found == _byId.end() || depth >= kMostNested)
          continue;
        const size_t count = countOf(found->second);
        if (count > left) {
          _leftOut.insert("copies of copies");
          continue;
        }
        left -= count;
        pugi::xml_node copy = child.append_copy(found->second);
        copy.remove_attribute("id");
        if (const std::string_view kind = copy.name();
            kind == "symbol" || kind == "svg")
          asGroup(copy, width, height);
        expand(child, depth + 1, left);
        continue;
      }
      expand(child, depth, left);
    }
  }

  // Without what is not drawn, or not by us. Gradients stay wherever they are.
  void prune(pugi::xml_node node) {
    static const std::map<std::string_view, const char *> kOut = {
        {"text", "text"},      {"image", "pictures"}, {"foreignObject", "text"},
        {"pattern", nullptr},  {"clipPath", nullptr}, {"mask", nullptr},
        {"marker", nullptr},   {"symbol", nullptr},   {"filter", nullptr},
        {"script", nullptr},   {"title", nullptr},    {"desc", nullptr},
        {"metadata", nullptr},
    };
    for (pugi::xml_node child = node.first_child(); child;) {
      const pugi::xml_node next = child.next_sibling();
      const std::string_view name = child.name();
      if (const auto out = kOut.find(name); out != kOut.end()) {
        if (out->second &&
            std::string_view(child.attribute("display").value()) != "none" &&
            std::string_view(node.name()) != "defs")
          _leftOut.insert(out->second);
        node.remove_child(child);
      } else if (child.type() == pugi::node_element) {
        if (name == "linearGradient" || name == "radialGradient") {
          // All of it is in it now.
          child.remove_attribute("href");
          child.remove_attribute("xlink:href");
        }
        for (const char *paint : {"fill", "stroke"})
          if (auto value = child.attribute(paint)) {
            // url(#id) with a colour to stand in for it.
            const std::string_view text = value.value();
            if (!text.starts_with("url("))
              continue;
            const std::string id = idIn(text);
            if (_gradients.contains(id)) {
              value = std::format("url(#{})", id).c_str();
            } else {
              _leftOut.insert("patterns");
              value = "none";
            }
          }
        prune(child);
      }
      child = next;
    }
  }

  pugi::xml_document &_document;
  std::vector<Rule> _rules;
  std::unordered_map<std::string, pugi::xml_node> _byId;
  std::map<std::string, pugi::xml_node> _gradients;
  std::set<std::string> _leftOut;
  std::array<float, 2> _page{0.0f, 0.0f}; // how large, in its own units
};

struct ImageDelete {
  void operator()(NSVGimage *image) const { nsvgDelete(image); }
};
using Parsed = std::unique_ptr<NSVGimage, ImageDelete>;

struct Writer : pugi::xml_writer {
  std::string text;
  void write(const void *data, size_t size) override {
    text.append(static_cast<const char *>(data), size);
  }
};

Parsed parse(std::string_view text, Result &result) {
  if (text.size() > kMostBytes) {
    result.error = "The file is too large to be a drawing.";
    return nullptr;
  }
  pugi::xml_document document;
  const auto read =
      document.load_buffer(text.data(), text.size(),
                           pugi::parse_default | pugi::parse_ws_pcdata_single);
  if (!read) {
    result.error = std::format("It is no SVG: {}.", read.description());
    return nullptr;
  }
  Preparation preparation(document);
  if (!preparation.run()) {
    result.error = "It is no SVG: there is no <svg> in it.";
    return nullptr;
  }
  result.leftOut = preparation.leftOut();
  Writer writer;
  for (const pugi::xml_node &node : document.children())
    if (std::string_view(node.name()) == "svg")
      node.print(writer, "", pugi::format_raw);
  Parsed parsed(nsvgParse(writer.text.data(), "px", 96.0f));
  if (!parsed)
    result.error = "It is no SVG that can be read.";
  return parsed;
}

// ── To a picture ─────────────────────────────────────────────────────────────

using PhOutlines::Outline;

PhColor colorOf(unsigned int color, float opacity) {
  const auto part = [&](int shift) {
    return static_cast<float>((color >> shift) & 0xffu) / 255.0f;
  };
  return {part(0), part(8), part(16), part(24) * opacity};
}

std::optional<PhVectorPaint> paintOf(const NSVGpaint &paint, float opacity) {
  PhVectorPaint result;
  if (paint.type == NSVG_PAINT_COLOR) {
    result.color = colorOf(paint.color, opacity);
    return result.color.a > 0.0f ? std::optional(result) : std::nullopt;
  }
  if (paint.type != NSVG_PAINT_LINEAR_GRADIENT &&
      paint.type != NSVG_PAINT_RADIAL_GRADIENT)
    return std::nullopt;
  const NSVGgradient &gradient = *paint.gradient;
  for (int i = 0; i < gradient.nstops; ++i)
    result.stops.push_back({std::clamp(gradient.stops[i].offset, 0.0f, 1.0f),
                            colorOf(gradient.stops[i].color, opacity)});
  if (result.stops.empty())
    return std::nullopt;
  result.spread =
      gradient.spread == NSVG_SPREAD_REFLECT  ? PhVectorPaint::Spread::Reflect
      : gradient.spread == NSVG_SPREAD_REPEAT ? PhVectorPaint::Spread::Repeat
                                              : PhVectorPaint::Spread::Pad;
  const float *m = gradient.xform;
  if (paint.type == NSVG_PAINT_RADIAL_GRADIENT) {
    result.kind = PhVectorPaint::Kind::Radial;
    std::copy(m, m + 6, result.toGradient.begin());
  } else {
    // Along Y there.
    result.kind = PhVectorPaint::Kind::Linear;
    result.toGradient = {m[1], -m[0], m[3], -m[2], m[5], -m[4]};
  }
  if (!std::ranges::all_of(result.toGradient,
                           [](float each) { return std::isfinite(each); })) {
    result.kind = PhVectorPaint::Kind::Solid;
    result.color = result.stops.back().color;
    result.stops.clear();
  }
  return result;
}

// The curves of a path as short lines, none further off than `tolerance`.
Outline flattened(const NSVGpath &path, float tolerance) {
  Outline line;
  if (path.npts < 1)
    return line;
  const auto point = [&](int i) {
    return PhVector2f(path.pts[i * 2], path.pts[i * 2 + 1]);
  };
  line.push_back(point(0));
  for (int i = 0; i + 3 < path.npts; i += 3) {
    const PhVector2f a = point(i), b = point(i + 1), c = point(i + 2),
                     d = point(i + 3);
    // How far it can be from the line at most, by how much it bends.
    const float bend = std::max(PhVector2f(a - b * 2.0f + c).norm(),
                                PhVector2f(b - c * 2.0f + d).norm());
    const float wanted = std::sqrt(0.75f * bend / tolerance);
    const int steps =
        std::isfinite(wanted)
            ? std::clamp(static_cast<int>(std::ceil(wanted)), 1, 256)
            : 1;
    for (int k = 1; k < steps; ++k) {
      const float t = static_cast<float>(k) / static_cast<float>(steps);
      const float u = 1.0f - t;
      line.push_back(PhVector2f(a * (u * u * u) + b * (3.0f * u * u * t) +
                                c * (3.0f * u * t * t) + d * (t * t * t)));
    }
    line.push_back(d);
  }
  return line;
}

// What of a way is on the page, which a line can leave and come back to.
void addWay(std::vector<PhVectorPicture::Shape::Way> &ways, const Outline &line,
            bool closed, const PhVector2f &page) {
  PhVectorPicture::Shape::Way way;
  for (const PhVector2f &p : line)
    if (std::isfinite(p.x()) && std::isfinite(p.y()) &&
        (way.points.empty() || p != way.points.back()))
      way.points.push_back(p);
  while (closed && way.points.size() > 1 &&
         way.points.front() == way.points.back())
    way.points.pop_back();
  way.closed = closed && way.points.size() > 2;
  const auto isOn = [&](const PhVector2f &p) {
    return p.x() >= 0.0f && p.y() >= 0.0f && p.x() <= page.x() &&
           p.y() <= page.y();
  };
  if (std::ranges::all_of(way.points, isOn)) {
    if (!way.points.empty())
      ways.push_back(std::move(way));
    return;
  }
  if (way.closed)
    way.points.push_back(way.points.front());
  const size_t first = ways.size();
  bool goesOn = false; // the piece before ends where this one begins
  for (size_t i = 1; i < way.points.size(); ++i) {
    const PhVector2f from = way.points[i - 1];
    const PhVector2f along(way.points[i] - from);
    float enters = 0.0f, leaves = 1.0f;
    for (int axis = 0; axis < 2; ++axis) {
      if (along[axis] == 0.0f) {
        if (from[axis] < 0.0f || from[axis] > page[axis])
          leaves = -1.0f;
        continue;
      }
      const float a = -from[axis] / along[axis];
      const float b = (page[axis] - from[axis]) / along[axis];
      enters = std::max(enters, std::min(a, b));
      leaves = std::min(leaves, std::max(a, b));
    }
    if (enters >= leaves) {
      goesOn = false;
      continue;
    }
    if (!goesOn || enters > 0.0f)
      ways.push_back({{PhVector2f(from + along * enters)}, false});
    ways.back().points.push_back(
        leaves >= 1.0f ? way.points[i] : PhVector2f(from + along * leaves));
    goesOn = leaves >= 1.0f;
  }
  // One that goes round was begun somewhere on the page, not at an end.
  if (way.closed && goesOn && ways.size() > first + 1 &&
      ways[first].points.front() == ways.back().points.back()) {
    ways.back().points.insert(ways.back().points.end(),
                              ways[first].points.begin() + 1,
                              ways[first].points.end());
    ways.erase(ways.begin() + static_cast<std::ptrdiff_t>(first));
  }
}

PhVectorPicture pictureOf(const NSVGimage &image) {
  PhVectorPicture picture;
  picture.size = {image.width, image.height};
  // An eighth of a pixel where it fills a screen of 4K.
  const float tolerance = std::max(image.width, image.height) / 30000.0f;
  const Outline whole[] = {{{0.0f, 0.0f},
                            {image.width, 0.0f},
                            {image.width, image.height},
                            {0.0f, image.height}}};
  const auto add = [&](std::vector<Outline> outlines, PhVectorPaint paint,
                       std::vector<PhVectorPicture::Shape::Way> ways = {}) {
    // What is off the page is not seen.
    if (std::ranges::any_of(outlines, [&](const Outline &outline) {
          return std::ranges::any_of(outline, [&](const PhVector2f &p) {
            return p.x() < 0.0f || p.y() < 0.0f || p.x() > image.width ||
                   p.y() > image.height;
          });
        }))
      outlines = PhOutlines::common(outlines, whole);
    if (outlines.empty())
      return false;
    picture.shapes.push_back(
        {std::move(outlines), std::move(paint), std::move(ways)});
    return true;
  };

  for (const NSVGshape *shape = image.shapes; shape; shape = shape->next) {
    if (!(shape->flags & NSVG_FLAGS_VISIBLE))
      continue;
    std::vector<Outline> lines;
    for (const NSVGpath *path = shape->paths; path; path = path->next)
      lines.push_back(flattened(*path, tolerance));
    bool isFilled = false;
    if (auto paint = paintOf(shape->fill, shape->opacity))
      isFilled = add(
          PhOutlines::enclosed(lines, shape->fillRule == NSVG_FILLRULE_EVENODD
                                          ? PhOutlines::Rule::EvenOdd
                                          : PhOutlines::Rule::NonZero),
          std::move(*paint));
    auto paint = paintOf(shape->stroke, shape->opacity);
    if (!paint || !(shape->strokeWidth > 0.0f))
      continue;
    PhOutlines::Pen pen;
    pen.width = shape->strokeWidth;
    pen.join = shape->strokeLineJoin == NSVG_JOIN_ROUND
                   ? PhOutlines::Pen::Join::Round
               : shape->strokeLineJoin == NSVG_JOIN_BEVEL
                   ? PhOutlines::Pen::Join::Bevel
                   : PhOutlines::Pen::Join::Miter;
    pen.cap =
        shape->strokeLineCap == NSVG_CAP_ROUND    ? PhOutlines::Pen::Cap::Round
        : shape->strokeLineCap == NSVG_CAP_SQUARE ? PhOutlines::Pen::Cap::Square
                                                  : PhOutlines::Pen::Cap::Butt;
    pen.miterLimit = shape->miterLimit;
    pen.tolerance = tolerance;
    std::vector<Outline> drawn;
    std::vector<PhVectorPicture::Shape::Way> ways;
    const auto draw = [&](const Outline &line, bool closed) {
      auto made = PhOutlines::stroke(line, closed, pen);
      if (!made.empty())
        addWay(ways, line, closed, picture.size);
      std::ranges::move(made, std::back_inserter(drawn));
    };
    size_t index = 0;
    for (const NSVGpath *path = shape->paths; path; path = path->next) {
      const Outline &line = lines[index++];
      if (shape->strokeDashCount > 0)
        for (const Outline &piece : PhOutlines::dashed(
                 line, path->closed,
                 std::span(shape->strokeDashArray,
                           static_cast<size_t>(shape->strokeDashCount)),
                 shape->strokeDashOffset))
          draw(piece, false);
      else
        draw(line, path->closed);
    }
    const size_t fill = picture.shapes.size() - 1;
    if (add(drawn.size() > 1 ? PhOutlines::enclosed(drawn) : std::move(drawn),
            std::move(*paint), std::move(ways)) &&
        isFilled)
      picture.shapes[fill].edged = true;
  }
  return picture;
}

} // namespace

Result read(std::string_view text) {
  Result result;
  const Parsed parsed = parse(text, result);
  if (!parsed)
    return result;
  if (!(parsed->width > 0.0f) || !(parsed->height > 0.0f) ||
      !std::isfinite(parsed->width) || !std::isfinite(parsed->height)) {
    result.error = "There is nothing drawn in it.";
    return result;
  }
  result.picture = std::make_shared<const PhVectorPicture>(pictureOf(*parsed));
  return result;
}

std::shared_ptr<PhImage> image(std::string_view text, int size) {
  Result result;
  const Parsed parsed = parse(text, result);
  if (!parsed || !(parsed->width > 0.0f) || !(parsed->height > 0.0f))
    return nullptr;
  const float scale =
      static_cast<float>(size) / std::max(parsed->width, parsed->height);
  if (!std::isfinite(scale))
    return nullptr;
  const int width =
      std::clamp(static_cast<int>(std::lround(parsed->width * scale)), 1, size);
  const int height = std::clamp(
      static_cast<int>(std::lround(parsed->height * scale)), 1, size);
  const std::unique_ptr<NSVGrasterizer, void (*)(NSVGrasterizer *)> rasterizer(
      nsvgCreateRasterizer(), nsvgDeleteRasterizer);
  if (!rasterizer)
    return nullptr;
  auto made = std::make_shared<PhImage>(width, height, PhPixelFormat::RGBA8);
  nsvgRasterize(rasterizer.get(), parsed.get(), 0.0f, 0.0f, scale, made->data(),
                width, height, width * 4);
  return made;
}

} // namespace PhSvg
