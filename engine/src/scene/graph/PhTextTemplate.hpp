#pragma once

#include "reflection/PhApi.hpp"
#include "reflection/PhVariant.hpp"

#include <functional>
#include <optional>
#include <string>
#include <string_view>
#include <vector>

// Text with holes for values: "{{order.customer.name}}" is the `name` of the
// `customer` of the value called `order` (phValueAt reads the path). Braces
// that hold no name -- JSON, CSS, a prompt's own -- are text.

// How a value is written into the text.
enum class PhTextEncoding {
  None,
  // Percent-encoded, for a URL. A hole that opens the text is left as it is:
  // it is the address itself.
  Url,
  // For a JSON document: inside quotes the value's text, escaped; anywhere
  // else a JSON value of its own, quotes and all.
  //
  //   {"zone": {{zone}}, "note": "seen at {{time}}"}
  Json,
  // Text in HTML: & < > " ' escaped and line breaks as <br>, so a value
  // cannot add markup (a mail's body).
  Html,
};

struct PhTextTemplate {
  // Where one is in the text, braces and all, and what it asks for.
  struct Hole {
    size_t begin = 0;
    size_t end = 0;
    std::string name;
    std::string path; // after the name (".items[0]"), "" for the whole value
  };
  static PH_API std::vector<Hole> holes(std::string_view text);
  // A hole's value by name; nothing when there is none.
  using Values = std::function<PhVariant(const std::string &)>;

  // The names its holes ask for, each once, in order.
  static PH_API std::vector<std::string> names(std::string_view text);
  // The text with every hole filled. What a path does not find is nothing,
  // and added to `missing` as it was written ("order.customer.name").
  static PH_API std::string fill(std::string_view text, const Values &values,
                                 PhTextEncoding encoding = PhTextEncoding::None,
                                 std::vector<std::string> *missing = nullptr);
  // The value of a text that is one hole and nothing else, kept as it is (a
  // list stays a list); nothing for any other text.
  static PH_API std::optional<PhVariant> value(std::string_view text,
                                               const Values &values);
};

// Text for HTML: & < > " ' as entities, each line break as <br>.
PH_API std::string phHtmlEscape(const std::string &text);
