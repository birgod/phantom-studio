#pragma once

#include "reflection/PhApi.hpp"

#include <string>
#include <string_view>

// Text for HTML: & < > " ' as entities, each line break as <br>.
PH_API std::string phHtmlEscape(std::string_view text);

// The text an HTML page says, for a reader that wants words: tags dropped,
// scripts and styles left out, blocks and breaks as new lines, entities read.
// `headings` writes h1..h6 as Markdown's # lines and keeps a <pre>'s spacing,
// for a document cut into pieces by its sections.
PH_API std::string phHtmlToText(std::string_view html, bool headings = false);

// What its <title> says, read; empty without one.
PH_API std::string phHtmlTitle(std::string_view html);
