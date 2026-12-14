#pragma once

#include <optional>
#include <string>
#include <string_view>
#include <utility>

// What a PhantomStudio sender says on every new connection: its full NDI name,
// as connection metadata. A receiver that hears a name other than the one it
// asked for knows it is on the wrong stream -- which nothing in the SDK tells
// it (see PhNdiSources::placement) -- and one that hears its own knows a
// reconnection reached the right sender without waiting on discovery.
// Senders of other makes say nothing here, and are judged by discovery alone.

inline std::string phNdiIdentityMetadata(std::string_view ndiName) {
  std::string escaped;
  for (const char c : ndiName) {
    switch (c) {
    case '&':
      escaped += "&amp;";
      break;
    case '"':
      escaped += "&quot;";
      break;
    case '<':
      escaped += "&lt;";
      break;
    case '>':
      escaped += "&gt;";
      break;
    default:
      escaped += c;
    }
  }
  return "<phantom_source name=\"" + escaped + "\"/>";
}

// The name in a metadata frame written by phNdiIdentityMetadata; none for any
// other metadata.
inline std::optional<std::string> phNdiIdentityName(std::string_view metadata) {
  constexpr std::string_view kOpen = "<phantom_source name=\"";
  const size_t begin = metadata.find(kOpen);
  if (begin == std::string_view::npos)
    return std::nullopt;
  const size_t from = begin + kOpen.size();
  const size_t end = metadata.find('"', from);
  if (end == std::string_view::npos)
    return std::nullopt;
  std::string name;
  for (size_t i = from; i < end; ++i) {
    if (metadata[i] != '&') {
      name += metadata[i];
      continue;
    }
    bool known = false;
    for (const auto &[entity, c] :
         {std::pair<std::string_view, char>{"&amp;", '&'},
          {"&quot;", '"'},
          {"&lt;", '<'},
          {"&gt;", '>'}})
      if (metadata.substr(i, entity.size()) == entity) {
        name += c;
        i += entity.size() - 1;
        known = true;
        break;
      }
    if (!known)
      name += '&';
  }
  return name;
}
