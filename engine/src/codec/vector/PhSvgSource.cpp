#include "codec/vector/PhSvgSource.hpp"

#include "codec/vector/PhSvgValues.hpp"
#include "core/PhString.hpp"

#include <algorithm>
#include <format>
#include <utility>

namespace {

constexpr size_t kMostBytes = 64 * 1024 * 1024;

std::string_view localName(const pugi::xml_node &node) {
  std::string_view name = node.name();
  if (const size_t colon = name.find(':'); colon != name.npos)
    name.remove_prefix(colon + 1);
  return name;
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
  return {PhString::trim(text.substr(0, colon)), PhString::trim(value)};
}

} // namespace

std::string PhSvgSource::read(std::string_view text) {
  if (text.size() > kMostBytes)
    return "The file is too large to be a drawing.";
  const auto read =
      _document.load_buffer(text.data(), text.size(),
                            pugi::parse_default | pugi::parse_ws_pcdata_single);
  if (!read)
    return std::format("It is no SVG: {}.", read.description());
  for (const pugi::xml_node &node : _document.children())
    if (node.type() == pugi::node_element && localName(node) == "svg")
      _root = node;
  if (!_root)
    return "It is no SVG: there is no <svg> in it.";
  tidy(_root, 0);
  std::ranges::stable_sort(_rules, {}, &Rule::weight);
  style(_root);
  return {};
}

pugi::xml_node PhSvgSource::byId(std::string_view id) const {
  const auto found = _byId.find(std::string(id));
  return found == _byId.end() ? pugi::xml_node() : found->second;
}

pugi::xml_node PhSvgSource::linked(const pugi::xml_node &node) const {
  const char *link = node.attribute("href")
                         ? node.attribute("href").value()
                         : node.attribute("xlink:href").value();
  return link[0] == '#' ? byId(link + 1) : pugi::xml_node();
}

bool PhSvgSource::Rule::fits(const pugi::xml_node &node,
                             const std::vector<std::string_view> &has) const {
  return (tag.empty() || tag == node.name()) &&
         (id.empty() || id == node.attribute("id").value()) &&
         std::ranges::all_of(classes, [&](const std::string &each) {
           return std::ranges::find(has, each) != has.end();
         });
}

void PhSvgSource::readSheet(std::string text) {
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
    if (PhString::trim(selectors).starts_with('@'))
      continue;
    for (const std::string_view selector : PhSvgValues::parts(selectors, ',')) {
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
      _rules.push_back(std::move(rule));
    }
  }
}

// Names without their prefix, the sheets read, and who has which id.
void PhSvgSource::tidy(pugi::xml_node node, int depth) {
  if (depth == 0) {
    node.set_name("svg");
    if (const auto id = node.attribute("id"))
      _byId.try_emplace(id.value(), node);
  }
  if (depth >= kDeepest) {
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
        readSheet(std::move(text));
        node.remove_child(child);
      } else {
        if (const auto id = child.attribute("id"))
          _byId.try_emplace(id.value(), child);
        tidy(child, depth + 1);
      }
    }
    child = next;
  }
}

// What a sheet says of an element goes between its attributes and its own
// style, and all of it into attributes, where the later wins.
void PhSvgSource::style(pugi::xml_node node) const {
  const std::string classes = node.attribute("class").value();
  const auto has = PhSvgValues::parts(classes, ' ');
  std::string text;
  for (const Rule &rule : _rules)
    if (rule.fits(node, has))
      text += rule.style + ";";
  text += node.attribute("style").value();
  node.remove_attribute("style");
  node.remove_attribute("class");
  for (const std::string_view part : PhSvgValues::parts(text, ';')) {
    const auto [name, value] = declaration(part);
    if (name.empty())
      continue;
    const std::string key(name);
    node.remove_attribute(key.c_str());
    node.append_attribute(key.c_str()) = std::string(value).c_str();
  }
  for (const pugi::xml_node &child : node.children())
    if (child.type() == pugi::node_element)
      style(child);
}
