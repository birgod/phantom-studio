#pragma once

#include <string>
#include <string_view>
#include <unordered_map>
#include <vector>

#include <pugixml.hpp>

// An SVG as its elements, each with all that is said of itself in attributes:
// what its style sheets say of it and its own style are among them, the later
// over the earlier. Names are without their prefix.
class PhSvgSource {
public:
  // Why it could not be read; empty when it was.
  std::string read(std::string_view text);

  const pugi::xml_node &root() const { return _root; }
  // The first one of that name; none if there is none.
  pugi::xml_node byId(std::string_view id) const;
  // Of what an element refers to.
  pugi::xml_node linked(const pugi::xml_node &node) const;

  // Deeper than anybody nests, and what follows goes down by recursion: what
  // is deeper is not there.
  static constexpr int kDeepest = 256;

private:
  // Of one element: its tag, classes and id. Nothing about what it is in.
  struct Rule {
    std::string tag, id;
    std::vector<std::string> classes;
    int weight = 0;
    std::string style;

    bool fits(const pugi::xml_node &node,
              const std::vector<std::string_view> &has) const;
  };
  void readSheet(std::string text);
  void tidy(pugi::xml_node node, int depth);
  void style(pugi::xml_node node) const;

  pugi::xml_document _document;
  pugi::xml_node _root;
  std::vector<Rule> _rules;
  std::unordered_map<std::string, pugi::xml_node> _byId;
};
