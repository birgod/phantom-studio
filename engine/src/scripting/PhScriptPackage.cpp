#include "scripting/PhScriptPackage.hpp"

#include "core/PhString.hpp"
#include "network/PhUrl.hpp"
#include "settings/PhCredentialSettings.hpp"

#include <algorithm>
#include <cctype>
#include <format>
#include <set>

namespace {

bool isIndexName(const std::string &name) {
  return !name.empty() && std::ranges::all_of(name, [](char c) {
    return PhString::isAsciiAlnum(c) || c == '-' || c == '_';
  });
}

// Plain http to this machine is a test's or a proxy's; to any other, a
// secret would cross the network readable.
bool sendsInTheClear(const std::string &url) {
  std::string lower = url;
  std::ranges::transform(lower, lower.begin(), [](unsigned char c) {
    return static_cast<char>(std::tolower(c));
  });
  if (lower.starts_with("sparse+"))
    lower.erase(0, 7);
  if (!lower.starts_with("http://"))
    return false;
  const std::string host = lower.substr(7, lower.find_first_of(":/", 7) - 7);
  return host != "localhost" && host != "127.0.0.1" && host != "[::1]";
}

void replaceAll(std::string &text, const std::string &what) {
  if (what.empty())
    return;
  for (size_t at = text.find(what); at != std::string::npos;
       at = text.find(what, at + 4))
    text.replace(at, what.size(), "****");
}

} // namespace

const PhScriptPackageIndex *
PhScriptPackageIndexes::find(const std::string &name) const {
  const auto it = std::ranges::find(list, name, &PhScriptPackageIndex::name);
  return it == list.end() ? nullptr : &*it;
}

std::string PhScriptPackageIndexes::problem() const {
  std::set<std::string> names;
  for (const auto &index : list) {
    if (!isIndexName(index.name))
      return std::format("The index name '{}' takes letters, digits, '-' and "
                         "'_' only",
                         index.name);
    if (!names.insert(index.name).second)
      return std::format("Two indexes are called '{}'", index.name);
    if (index.url.empty())
      return std::format("The index '{}' has no URL", index.name);
    if (index.credential.empty())
      continue;
    if (!secrets.contains(index.name))
      return phNoSecretMessage(index.credential);
    if (sendsInTheClear(index.url))
      return std::format("The index '{}' would get its secret over plain "
                         "http: give it an https URL",
                         index.name);
  }
  return {};
}

std::pair<std::string, std::string>
PhScriptPackageIndexes::userOf(const std::string &secret) {
  const size_t colon = secret.find(':');
  if (colon == std::string::npos)
    return {secret, {}};
  return {secret.substr(0, colon), secret.substr(colon + 1)};
}

std::string
PhScriptPackageIndexes::urlWithSecret(const PhScriptPackageIndex &index) const {
  const auto secret = secrets.find(index.name);
  const size_t scheme = index.url.find("://");
  if (secret == secrets.end() || scheme == std::string::npos)
    return index.url;
  const auto [user, password] = userOf(secret->second);
  std::string userinfo = phUrlEncode(user);
  if (!password.empty())
    userinfo += ":" + phUrlEncode(password);
  return index.url.substr(0, scheme + 3) + userinfo + "@" +
         index.url.substr(scheme + 3);
}

std::string PhScriptPackageIndexes::redacted(std::string text) const {
  for (const auto &[name, secret] : secrets) {
    const auto [user, password] = userOf(secret);
    // The longest first: the whole before a part of it.
    replaceAll(text, secret);
    replaceAll(text, phUrlEncode(secret));
    replaceAll(text, password);
    replaceAll(text, phUrlEncode(password));
    if (password.empty()) {
      replaceAll(text, user);
      replaceAll(text, phUrlEncode(user));
    }
  }
  return text;
}
