#include "db/PhSqlBind.hpp"

#include <algorithm>
#include <map>

namespace {

bool isNameStart(char c) {
  return (c >= 'a' && c <= 'z') || (c >= 'A' && c <= 'Z') || c == '_';
}
bool isNameChar(char c) { return isNameStart(c) || (c >= '0' && c <= '9'); }

// Walks `sql`, copying what is not a parameter to `out` and calling `onParam`
// for each `:name`.
template <typename OnParam>
void scan(std::string_view sql, const PhSqlDialect &dialect, std::string *out,
          OnParam &&onParam) {
  const size_t n = sql.size();
  size_t i = 0;
  auto copy = [&](size_t from, size_t to) {
    if (out)
      out->append(sql.substr(from, to - from));
  };
  // The end of a quoted run opened at `i` by `quote`: a doubled quote stays
  // inside, as does an escaped one where backslashes escape.
  auto quoted = [&](size_t at, char quote, bool backslashes) {
    size_t j = at + 1;
    while (j < n) {
      if (backslashes && sql[j] == '\\') {
        j += 2;
        continue;
      }
      if (sql[j] == quote) {
        if (j + 1 < n && sql[j + 1] == quote) {
          j += 2;
          continue;
        }
        return j + 1;
      }
      ++j;
    }
    return n;
  };

  while (i < n) {
    const char c = sql[i];
    size_t end = i + 1;
    if (c == '\'') {
      // E'...' is PostgreSQL's escaped string.
      const bool escaped = i > 0 && (sql[i - 1] == 'E' || sql[i - 1] == 'e') &&
                           (i < 2 || !isNameChar(sql[i - 2]));
      end = quoted(i, '\'', dialect.backslashEscapes || escaped);
    } else if (c == '"' || c == '`') {
      end = quoted(i, c, false);
    } else if (c == '-' && i + 1 < n && sql[i + 1] == '-') {
      end = sql.find('\n', i);
      end = end == std::string_view::npos ? n : end;
    } else if (c == '/' && i + 1 < n && sql[i + 1] == '*') {
      end = sql.find("*/", i + 2);
      end = end == std::string_view::npos ? n : end + 2;
    } else if (c == '$' && (i == 0 || !isNameChar(sql[i - 1]))) {
      // $tag$ ... $tag$ (the tag may be empty); $1 is a placeholder.
      size_t j = i + 1;
      if (j < n && isNameStart(sql[j]))
        while (j < n && isNameChar(sql[j]))
          ++j;
      if (j < n && sql[j] == '$') {
        const std::string_view tag = sql.substr(i, j - i + 1);
        const size_t close = sql.find(tag, j + 1);
        end = close == std::string_view::npos ? n : close + tag.size();
      }
    } else if (c == ':' && i + 1 < n && sql[i + 1] == ':') {
      end = i + 2; // ::type
    } else if (c == ':' && i + 1 < n && isNameStart(sql[i + 1]) &&
               (i == 0 || sql[i - 1] != ':')) {
      size_t j = i + 1;
      while (j < n && isNameChar(sql[j]))
        ++j;
      onParam(std::string(sql.substr(i + 1, j - i - 1)));
      i = j;
      continue;
    }
    copy(i, end);
    i = end;
  }
}

} // namespace

PhSqlBound phSqlBind(std::string_view sql, const PhSqlDialect &dialect) {
  PhSqlBound bound;
  bound.sql.reserve(sql.size());
  std::map<std::string, size_t> numbered;
  scan(sql, dialect, &bound.sql, [&](std::string name) {
    if (dialect.placeholder == PhSqlDialect::Placeholder::Question) {
      bound.sql += '?';
      bound.params.push_back(std::move(name));
      return;
    }
    auto [it, added] = numbered.emplace(name, bound.params.size() + 1);
    if (added)
      bound.params.push_back(std::move(name));
    bound.sql += '$';
    bound.sql += std::to_string(it->second);
  });
  return bound;
}

std::vector<std::string> phSqlParamNames(std::string_view sql) {
  std::vector<std::string> names;
  scan(sql, PhSqlDialect{}, nullptr, [&](std::string name) {
    if (std::find(names.begin(), names.end(), name) == names.end())
      names.push_back(std::move(name));
  });
  return names;
}

PhSqlStatement phSqlStatement(const PhSqlBound &bound, const PhSqlArgs &args,
                              std::vector<std::string> *missing) {
  PhSqlStatement statement;
  statement.sql = bound.sql;
  statement.params.reserve(bound.params.size());
  for (const std::string &name : bound.params) {
    const auto found = args.find(name);
    if (found != args.end()) {
      statement.params.push_back(found->second);
      continue;
    }
    statement.params.emplace_back();
    if (missing &&
        std::find(missing->begin(), missing->end(), name) == missing->end())
      missing->push_back(name);
  }
  return statement;
}

std::string phSqlQuoteIdentifier(std::string_view name,
                                 const PhSqlDialect &dialect) {
  const char quote = dialect.identifierQuote;
  std::string quoted(1, quote);
  for (const char c : name) {
    if (c == quote)
      quoted += quote;
    quoted += c;
  }
  quoted += quote;
  return quoted;
}

std::string phSqlQuoteTable(std::string_view name,
                            const PhSqlDialect &dialect) {
  std::string quoted;
  while (true) {
    const size_t dot = name.find('.');
    quoted += phSqlQuoteIdentifier(name.substr(0, dot), dialect);
    if (dot == std::string_view::npos)
      return quoted;
    quoted += '.';
    name.remove_prefix(dot + 1);
  }
}
