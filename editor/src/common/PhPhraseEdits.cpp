#include "common/PhPhraseEdits.hpp"

#include <core/PhCodePoints.hpp>
#include <font/PhTextPhrases.hpp>

#include <QCoreApplication>
#include <QTextBoundaryFinder>
#include <QVariantMap>
#include <QtQml>
#include <algorithm>
#include <string>

namespace {

bool isPut(char32_t c) { return c == kPhZeroWidthSpace || c == kPhWordJoiner; }
bool isPut(QChar c) { return isPut(static_cast<char32_t>(c.unicode())); }

std::u32string pointsOf(const QString &text) { return text.toStdU32String(); }

bool isStart(const std::vector<uint32_t> &starts, size_t at) {
  return std::ranges::binary_search(starts, static_cast<uint32_t>(at));
}

} // namespace

QVariantList PhPhraseEdits::lines(const QString &text, int most) const {
  const std::u32string points = pointsOf(text);
  const std::vector<uint32_t> starts = phPhraseStarts(points);
  // Which of them each unit of the plain text is.
  const QString shown = plain(text);
  std::vector<size_t> at;
  for (size_t i = 0; i < points.size(); ++i)
    if (!isPut(points[i]))
      at.insert(at.end(), points[i] > 0xFFFF ? 2 : 1, i);

  QVariantList lines, phrases, letters;
  QString gap;
  const auto endPhrase = [&] {
    if (!letters.isEmpty())
      phrases.append(QVariantMap{{"gap", gap}, {"letters", letters}});
    letters.clear();
  };
  const auto endLine = [&] {
    endPhrase();
    lines.append(QVariant(phrases));
    phrases.clear();
    gap.clear();
  };
  QTextBoundaryFinder finder(QTextBoundaryFinder::Grapheme, shown);
  for (qsizetype from = 0, to; most > 0 && (to = finder.toNextBoundary()) >= 0;
       from = to) {
    const size_t i = at[static_cast<size_t>(from)];
    if (shown[to - 1] == u'\n') { // as "\r\n" is one
      endLine();
      continue;
    }
    if (phIsSpace(points[i])) {
      endPhrase();
      gap = phrases.isEmpty() ? QString() : QStringLiteral("space");
      continue;
    }
    bool isCut = false, isJoined = false;
    for (size_t k = i; k > 0 && isPut(points[k - 1]); --k)
      (points[k - 1] == kPhZeroWidthSpace ? isCut : isJoined) = true;
    if (!letters.isEmpty() && (isCut || isStart(starts, i))) {
      endPhrase();
      gap = isCut ? QStringLiteral("cut") : QStringLiteral("told");
    }
    letters.append(QVariantMap{{"text", shown.mid(from, to - from)},
                               {"at", static_cast<int>(i)},
                               {"isJoined", isJoined && !letters.isEmpty()}});
    --most;
  }
  endLine();
  return lines;
}

QString PhPhraseEdits::toggled(const QString &text, int at) const {
  std::u32string points = pointsOf(text);
  if (at <= 0 || static_cast<size_t>(at) >= points.size())
    return text;
  const auto letter = static_cast<size_t>(at);
  size_t from = letter;
  while (from > 0 && isPut(points[from - 1]))
    --from;
  const bool isParted = points.find(kPhZeroWidthSpace, from) < letter ||
                        isStart(phPhraseStarts(points), letter);
  points.erase(from, letter - from);
  if (isStart(phPhraseStarts(points), from) == isParted)
    points.insert(from, 1, isParted ? kPhWordJoiner : kPhZeroWidthSpace);
  return QString::fromStdU32String(points);
}

bool PhPhraseEdits::isCorrected(const QString &text) const {
  return std::ranges::any_of(text, [](QChar c) { return isPut(c); });
}

QString PhPhraseEdits::plain(const QString &text) const {
  QString plain = text;
  plain.removeIf([](QChar c) { return isPut(c); });
  return plain;
}

QString PhPhraseEdits::retyped(const QString &text,
                               const QString &typed) const {
  const QString before = plain(text);
  if (before == typed)
    return text;
  const qsizetype shorter = std::min(before.size(), typed.size());
  qsizetype head = 0, tail = 0;
  while (head < shorter && before[head] == typed[head])
    ++head;
  while (tail < shorter - head &&
         before[before.size() - 1 - tail] == typed[typed.size() - 1 - tail])
    ++tail;

  // As much of the text itself, and what was put on the side of the change.
  qsizetype from = 0, to = text.size();
  for (qsizetype n = head; n > 0; ++from)
    n -= isPut(text[from]) ? 0 : 1;
  for (qsizetype n = tail; n > 0; --to)
    n -= isPut(text[to - 1]) ? 0 : 1;
  const bool isTaken = head + tail == typed.size();
  if (!isTaken) {
    while (from < to && isPut(text[from]))
      ++from;
    while (to > from && isPut(text[to - 1]))
      --to;
  }
  return text.first(from) + typed.sliced(head, typed.size() - head - tail) +
         text.sliced(to);
}

static void registerQmlTypes_PhPhraseEdits() {
  qmlRegisterType<PhPhraseEdits>("Phantom", 1, 0, "PhPhraseEdits");
}
Q_COREAPP_STARTUP_FUNCTION(registerQmlTypes_PhPhraseEdits)
