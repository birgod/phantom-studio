#include "graph/nodes/data/PhReadFeedNode.hpp"

#include "core/PhCharset.hpp"
#include "core/PhCodePoints.hpp"
#include "core/PhDateTime.hpp"
#include "core/PhString.hpp"
#include "graph/PhGraphPort.hpp"
#include "graph/PhListValue.hpp"
#include "reflection/PhReflection.hpp"

#include <algorithm>
#include <array>
#include <charconv>
#include <chrono>
#include <format>
#include <iterator>
#include <optional>
#include <sstream>
#include <string>
#include <string_view>
#include <utility>
#include <vector>

#include <pugixml.hpp>

namespace {

std::string lowered(std::string_view text) {
  std::string lower(text);
  std::ranges::transform(lower, lower.begin(), PhString::toAsciiLower);
  return lower;
}

// ── Texts ────────────────────────────────────────────────────────────────────

// What an entity stands for: "amp", "#8217", "#x2019". Empty for one that is
// not known.
std::string entity(std::string_view name) {
  if (name.starts_with('#')) {
    name.remove_prefix(1);
    const bool isHex = name.starts_with('x') || name.starts_with('X');
    if (isHex)
      name.remove_prefix(1);
    uint32_t point = 0;
    const auto [end, error] = std::from_chars(
        name.data(), name.data() + name.size(), point, isHex ? 16 : 10);
    if (name.empty() || error != std::errc() ||
        end != name.data() + name.size() || point == 0 || point > 0x10ffff ||
        (point >= 0xd800 && point < 0xe000))
      return {};
    const char32_t one = point;
    return phFromCodePoints({&one, 1});
  }
  static constexpr std::pair<std::string_view, char32_t> kKnown[] = {
      {"amp", U'&'},         {"lt", U'<'},          {"gt", U'>'},
      {"quot", U'"'},        {"apos", U'\''},       {"nbsp", U' '},
      {"hellip", U'\u2026'}, {"ndash", U'\u2013'},  {"mdash", U'\u2014'},
      {"lsquo", U'\u2018'},  {"rsquo", U'\u2019'},  {"ldquo", U'\u201c'},
      {"rdquo", U'\u201d'},  {"laquo", U'\u00ab'},  {"raquo", U'\u00bb'},
      {"middot", U'\u00b7'}, {"bull", U'\u2022'},   {"copy", U'\u00a9'},
      {"reg", U'\u00ae'},    {"trade", U'\u2122'},  {"deg", U'\u00b0'},
      {"times", U'\u00d7'},  {"euro", U'\u20ac'},   {"pound", U'\u00a3'},
      {"yen", U'\u00a5'},    {"eacute", U'\u00e9'}, {"egrave", U'\u00e8'},
      {"agrave", U'\u00e0'}, {"ccedil", U'\u00e7'}, {"auml", U'\u00e4'},
      {"ouml", U'\u00f6'},   {"uuml", U'\u00fc'},   {"szlig", U'\u00df'}};
  const auto *found = std::ranges::find(
      kKnown, name, &std::pair<std::string_view, char32_t>::first);
  return found == std::end(kKnown) ? std::string()
                                   : phFromCodePoints({&found->second, 1});
}

// Whether a "<" at `at` begins a tag, a comment or the like, and is not one of
// "a < b".
bool isTag(std::string_view page, size_t at) {
  if (at + 1 >= page.size())
    return false;
  const char next = page[at + 1];
  return PhString::isAsciiAlpha(next) || next == '/' || next == '!' ||
         next == '?';
}

// The value of a tag's attribute, as it is written there; empty without it.
std::string attribute(std::string_view tag, std::string_view name) {
  const std::string lower = lowered(tag);
  for (size_t at = lower.find(name); at != std::string::npos;
       at = lower.find(name, at + 1)) {
    size_t value = at + name.size();
    if (at == 0 || !PhString::isAsciiSpace(lower[at - 1]) ||
        value + 1 >= tag.size() || tag[value] != '=')
      continue;
    const char quote = tag[++value];
    if (quote != '"' && quote != '\'')
      return std::string(
          tag.substr(value, tag.find_first_of(" />", value) - value));
    const size_t end = tag.find(quote, value + 1);
    if (end == std::string_view::npos)
      return {};
    return std::string(tag.substr(value + 1, end - value - 1));
  }
  return {};
}

// The text of a piece of a web page, with a line where the page would begin
// one. `picture` is given the address of the first there is in it.
std::string plain(std::string_view page, std::string *picture = nullptr) {
  std::string out;
  // Spaces and lines wait for what comes after them, so that none are at the
  // ends and never two by each other.
  bool isApart = false;
  bool isBroken = false;
  const auto put = [&](std::string_view some) {
    if (!out.empty() && (isApart || isBroken))
      out += isBroken ? '\n' : ' ';
    isApart = isBroken = false;
    out += some;
  };
  size_t at = 0;
  while (at < page.size()) {
    const char c = page[at];
    if (c == '<' && isTag(page, at)) {
      if (page.substr(at).starts_with("<!--")) {
        const size_t end = page.find("-->", at + 4);
        at = end == std::string_view::npos ? page.size() : end + 3;
        continue;
      }
      const size_t end = std::min(page.find('>', at), page.size());
      const std::string_view tag = page.substr(at + 1, end - at - 1);
      const size_t letters = tag.starts_with('/') ? 1 : 0;
      size_t last = letters;
      while (last < tag.size() && (PhString::isAsciiAlpha(tag[last]) ||
                                   PhString::isAsciiDigit(tag[last])))
        ++last;
      const std::string name = lowered(tag.substr(letters, last - letters));
      at = std::min(end + 1, page.size());
      static constexpr std::string_view kBreaks[] = {
          "br", "p",  "div", "li", "ul", "ol", "tr",         "table",
          "h1", "h2", "h3",  "h4", "h5", "h6", "blockquote", "figure"};
      if (std::ranges::find(kBreaks, name) != std::end(kBreaks))
        isBroken = true;
      if (letters == 0 && (name == "script" || name == "style")) {
        // What is in these is not for reading.
        const size_t close = lowered(page.substr(at)).find("</" + name);
        at = close == std::string::npos ? page.size() : at + close;
      } else if (picture && picture->empty() && name == "img") {
        *picture = plain(attribute(tag, "src"));
      }
      continue;
    }
    if (c == '&') {
      const size_t end = page.find(';', at);
      if (end != std::string_view::npos && end - at <= 10) {
        const std::string meant = entity(page.substr(at + 1, end - at - 1));
        if (!meant.empty()) {
          if (meant == " ")
            isApart = true;
          else
            put(meant);
          at = end + 1;
          continue;
        }
      }
    }
    if (PhString::isAsciiSpace(c))
      isApart = true;
    else
      put({&c, 1});
    ++at;
  }
  return out;
}

std::string inOneLine(std::string text) {
  std::ranges::replace(text, '\n', ' ');
  return text;
}

std::string trimmed(std::string_view text) {
  constexpr std::string_view kSpaces = " \t\r\n";
  const size_t first = text.find_first_not_of(kSpaces);
  if (first == std::string_view::npos)
    return {};
  return std::string(
      text.substr(first, text.find_last_not_of(kSpaces) - first + 1));
}

// What an element holds, markup and all: Atom may have it as elements.
std::string held(const pugi::xml_node &node) {
  std::ostringstream out;
  for (const pugi::xml_node &child : node.children()) {
    if (child.type() == pugi::node_pcdata || child.type() == pugi::node_cdata)
      out << child.value();
    else
      child.print(out, "", pugi::format_raw);
  }
  return trimmed(out.str());
}

// ── Dates ────────────────────────────────────────────────────────────────────

struct Moment {
  PhDateTime local;
  int64_t time = 0;
};

std::optional<int> numberAt(std::string_view &text, size_t most) {
  size_t digits = 0;
  while (digits < std::min(most, text.size()) &&
         PhString::isAsciiDigit(text[digits]))
    ++digits;
  int value = 0;
  if (digits == 0)
    return std::nullopt;
  std::from_chars(text.data(), text.data() + digits, value);
  text.remove_prefix(digits);
  return value;
}
bool taken(std::string_view &text, char c) {
  if (!text.starts_with(c))
    return false;
  text.remove_prefix(1);
  return true;
}
void skipSpaces(std::string_view &text) {
  while (!text.empty() && PhString::isAsciiSpace(text[0]))
    text.remove_prefix(1);
}

// "+09:00", "-0500", "Z", "GMT", "EST": how many seconds ahead. One there is
// not, or that nobody knows, is none ahead.
int zoneOf(std::string_view text) {
  skipSpaces(text);
  if (text.starts_with('+') || text.starts_with('-')) {
    const int sign = text[0] == '-' ? -1 : 1;
    text.remove_prefix(1);
    const int hours = numberAt(text, 2).value_or(0);
    taken(text, ':');
    return sign * (hours * 60 + numberAt(text, 2).value_or(0)) * 60;
  }
  static constexpr std::pair<std::string_view, int> kZones[] = {
      {"EST", -5}, {"EDT", -4}, {"CST", -6}, {"CDT", -5}, {"MST", -7},
      {"MDT", -6}, {"PST", -8}, {"PDT", -7}, {"JST", 9}};
  for (const auto &[name, hours] : kZones)
    if (text.starts_with(name))
      return hours * 3600;
  return 0;
}

// As Atom has it, "2026-06-19T12:30:00+09:00", or as RSS does, "Fri, 19 Jun
// 2026 12:30:00 +0900".
std::optional<Moment> momentOf(std::string_view text) {
  skipSpaces(text);
  std::optional<int> year, month, day;
  bool isLetters = false;
  if (text.size() >= 5 && PhString::isAsciiDigit(text[0]) && text[4] == '-') {
    year = numberAt(text, 4);
    taken(text, '-');
    month = numberAt(text, 2);
    day = taken(text, '-') ? numberAt(text, 2) : 1;
    if (!taken(text, 'T'))
      taken(text, 't');
  } else {
    isLetters = true;
    // The day of the week says nothing new.
    while (!text.empty() && !PhString::isAsciiDigit(text[0]))
      text.remove_prefix(1);
    day = numberAt(text, 2);
    skipSpaces(text);
    static constexpr std::string_view kMonths[] = {"jan", "feb", "mar", "apr",
                                                   "may", "jun", "jul", "aug",
                                                   "sep", "oct", "nov", "dec"};
    const auto *found = std::ranges::find(kMonths, lowered(text.substr(0, 3)));
    if (found == std::end(kMonths))
      return std::nullopt;
    month = static_cast<int>(found - kMonths) + 1;
    while (!text.empty() && !PhString::isAsciiDigit(text[0]))
      text.remove_prefix(1);
    year = numberAt(text, 4);
    if (year && *year < 100)
      *year += *year < 50 ? 2000 : 1900;
  }
  if (!year || !month || !day)
    return std::nullopt;
  const std::chrono::year_month_day date{std::chrono::year(*year),
                                         std::chrono::month(*month),
                                         std::chrono::day(*day)};
  if (!date.ok())
    return std::nullopt;

  skipSpaces(text);
  const auto hour = numberAt(text, 2);
  if (!hour && !isLetters) {
    // A day, wherever one is.
    const PhDateTime local(*year, *month, *day, 0, 0, 0);
    return Moment{local, local.toUnixSeconds()};
  }
  int minute = 0;
  int second = 0;
  if (taken(text, ':'))
    minute = numberAt(text, 2).value_or(0);
  if (taken(text, ':'))
    second = numberAt(text, 2).value_or(0);
  if (taken(text, '.'))
    numberAt(text, text.size());
  if (hour.value_or(0) > 24 || minute > 59 || second > 60)
    return std::nullopt;
  const int64_t days = std::chrono::sys_days(date).time_since_epoch().count();
  const int64_t time = days * 86400 + hour.value_or(0) * 3600 + minute * 60 +
                       second - zoneOf(text);
  return Moment{PhDateTime::fromUnixSeconds(time), time};
}

// ── The feed ─────────────────────────────────────────────────────────────────

// The first of these that an element has with anything in it.
std::string firstOf(const pugi::xml_node &node,
                    std::initializer_list<const char *> names) {
  for (const char *name : names)
    for (const pugi::xml_node &child : node.children(name))
      if (std::string text = held(child); !text.empty())
        return text;
  return {};
}

bool isPicture(const pugi::xml_node &node) {
  const std::string_view kind = node.attribute("type").value();
  return kind.starts_with("image/") ||
         (kind.empty() &&
          std::string_view(node.attribute("medium").value()) == "image");
}

std::string pictureOf(const pugi::xml_node &entry) {
  for (const pugi::xml_node &from : {entry, entry.child("media:group")}) {
    for (const pugi::xml_node &media : from.children("media:content"))
      if (isPicture(media) && media.attribute("url"))
        return media.attribute("url").value();
    if (const auto thumbnail = from.child("media:thumbnail"))
      return thumbnail.attribute("url").value();
  }
  for (const pugi::xml_node &enclosure : entry.children("enclosure"))
    if (isPicture(enclosure))
      return enclosure.attribute("url").value();
  for (const pugi::xml_node &link : entry.children("link"))
    if (isPicture(link) &&
        std::string_view(link.attribute("rel").value()) == "enclosure")
      return link.attribute("href").value();
  return entry.child("itunes:image").attribute("href").value();
}

std::string linkOf(const pugi::xml_node &entry) {
  for (const pugi::xml_node &link : entry.children("link")) {
    if (const auto href = link.attribute("href")) {
      const std::string_view kind = link.attribute("rel").value();
      if (kind.empty() || kind == "alternate")
        return href.value();
    } else if (std::string text = held(link); !text.empty()) {
      return text;
    }
  }
  // Which is one, unless it says that it is not.
  const pugi::xml_node id = entry.child("guid");
  if (std::string text = held(id);
      text.starts_with("http") &&
      std::string_view(id.attribute("isPermaLink").value()) != "false")
    return text;
  return {};
}

PhVariant entryOf(const pugi::xml_node &entry) {
  PhValueObject made;
  const auto say = [&](const char *name, std::string text) {
    if (!text.empty())
      made[name] = PhVariant(std::move(text));
  };
  std::string picture = pictureOf(entry);
  say("title", inOneLine(plain(firstOf(entry, {"title", "media:title"}))));
  // The short one of them where there are both. Either may have the picture.
  std::string within;
  std::string text = plain(firstOf(entry, {"description", "summary"}), &within);
  const std::string whole =
      plain(firstOf(entry, {"content:encoded", "content"}), &within);
  say("text", text.empty() ? whole : std::move(text));
  say("picture", picture.empty() ? within : std::move(picture));
  say("link", linkOf(entry));
  std::string author = firstOf(entry, {"dc:creator"});
  if (author.empty())
    author = firstOf(entry.child("author"), {"name"});
  if (author.empty())
    author = firstOf(entry, {"author", "itunes:author"});
  say("author", inOneLine(plain(author)));
  say("id", firstOf(entry, {"guid", "id"}));
  if (const auto moment = momentOf(firstOf(
          entry, {"pubDate", "published", "dc:date", "updated", "date"}))) {
    made["date"] = PhVariant(moment->local.toIso8601());
    made["time"] = PhVariant(static_cast<double>(moment->time));
  }
  return phObjectValue(std::move(made));
}

// As UTF-8, where the text says that it is something pugixml does not read.
std::string readable(std::string text) {
  const std::string_view head = std::string_view(text).substr(0, 200);
  const size_t begin = head.find("<?xml");
  if (begin == std::string_view::npos)
    return text;
  const std::string charset =
      attribute(head.substr(begin, head.find("?>") - begin), "encoding");
  const std::string lower = lowered(charset);
  // One that was made UTF-8 on its way here still says what it was.
  if (charset.empty() || lower == "utf-8" || lower.starts_with("utf-16") ||
      phIsValidUtf8(text))
    return text;
  return phToUtf8(text, charset).value_or(std::move(text));
}

} // namespace

struct PhReadFeedNode::Impl {
  explicit Impl(PhReadFeedNode *node) : status(node) {}
  PhStatus status;
};

PhReadFeedNode::PhReadFeedNode() : _impl(std::make_unique<Impl>(this)) {
  setName("Read Feed");
  setExecutionPolicy(PhGraphExecutionPolicy::OnInputChanged);
  addInput("text", "string");
  addOutput("items", "json");
  addOutput("count", "number");
  addOutput("title", "string");
}

PhReadFeedNode::~PhReadFeedNode() = default;

PhDiagnostic PhReadFeedNode::status() const { return _impl->status.get(); }

void PhReadFeedNode::onStart() {
  PhGraphNode::onStart();
  _impl->status.notInUse();
}

void PhReadFeedNode::process() {
  const PhVariant &given = findInput("text")->value();
  if (!given.isString() || given.toString().empty())
    return;
  const std::string text = readable(given.toString());
  pugi::xml_document document;
  const pugi::xml_parse_result read = document.load_buffer(
      text.data(), text.size(), pugi::parse_default | pugi::parse_ws_pcdata,
      phIsValidUtf8(text) ? pugi::encoding_utf8 : pugi::encoding_auto);
  // One that breaks off still has the entries before that, but may be half of
  // one: better all of the last that was whole.
  if (!read) {
    _impl->status.error(std::format("No feed: {}", read.description()));
    return;
  }
  // RSS has the entries within the channel, 0.9 and 1.0 beside it.
  const pugi::xml_node root = document.document_element();
  const std::string_view kind = root.name();
  const bool isAtom = kind == "feed";
  if (!isAtom && kind != "rss" && kind != "rdf:RDF") {
    _impl->status.error(
        std::format("No feed: it is a page of another kind ({})", kind));
    return;
  }
  const pugi::xml_node about = isAtom ? root : root.child("channel");
  const pugi::xml_node within = kind == "rss" ? about : root;
  PhValueList items;
  for (const pugi::xml_node &entry : within.children(isAtom ? "entry" : "item"))
    items.push_back(entryOf(entry));
  _impl->status.ok(std::format("{} entries", items.size()));
  findOutput("title")->setValue(
      PhVariant(inOneLine(plain(firstOf(about, {"title"})))));
  findOutput("count")->setValue(PhVariant(static_cast<double>(items.size())));
  findOutput("items")->setValue(phListValue(std::move(items)));
}

PH_REGISTRATION {
  PhType<PhReadFeedNode>("ReadFeedNode")
      .module("Graph")
      .constructor<>()
      .base<PhGraphNode>()
      .typeMeta(PhMeta::Category, "Data")
      .typeMeta(PhMeta::Label, "Read Feed")
      .typeMeta(PhMeta::Description,
                "The entries of a news feed (RSS or Atom) as a list, from the "
                "response of an HTTP Request. Each has what the feed says of "
                "it: title, text, link, author, date, time, picture and id. "
                "What is no feed leaves the last one as it was.")
      .readOnlyProperty("status", &PhReadFeedNode::status)
      .meta(PhMeta::Description, "Whether what came in was a feed.");
}
