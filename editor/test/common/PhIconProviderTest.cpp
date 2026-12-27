#include "common/PhIconProvider.hpp"

#include <QDirIterator>
#include <QFile>
#include <QImage>
#include <QRegularExpression>
#include <string>

#include <gtest/gtest.h>

namespace {
constexpr int kSize = 96; // four pixels to a unit of the drawings

QImage iconOf(const QString &name, const QString &query = {}) {
  PhIconProvider provider;
  QSize size;
  return provider.requestImage(name + query, &size, {kSize, kSize});
}

// How much of a part of it is drawn on, in units of the drawings.
double inked(const QImage &image, const QRect &part) {
  double sum = 0.0;
  const int unit = kSize / 24;
  for (int y = part.top() * unit; y < (part.bottom() + 1) * unit; ++y)
    for (int x = part.left() * unit; x < (part.right() + 1) * unit; ++x)
      sum += qAlpha(image.pixel(x, y)) / 255.0;
  return sum / (part.width() * part.height() * unit * unit);
}
} // namespace

TEST(PhIconProviderTest, AnIconIsDrawnInTheColorAskedFor) {
  const QImage icon = iconOf("plus", "?color=%23ff8000");
  EXPECT_EQ(icon.pixelColor(kSize / 2, kSize / 2), QColor("#ff8000"));
  EXPECT_EQ(icon.pixelColor(4, 4).alpha(), 0);
}

TEST(PhIconProviderTest, AFilledOneIsFilled) {
  const QRect middle(11, 11, 2, 2);
  EXPECT_EQ(inked(iconOf("keyframe"), middle), 0.0);
  EXPECT_EQ(inked(iconOf("keyframe.filled"), middle), 1.0);
}

TEST(PhIconProviderTest, ABadgeIsInItsCornerWithRoomAroundIt) {
  struct Corner {
    const char *at;
    int x, y; // of the middle of the badge, from the left and the top
  };
  for (const auto &[at, x, y] :
       {Corner{"", 19, 19}, Corner{"@br", 19, 19}, Corner{"@bl", 4, 19},
        Corner{"@tr", 19, 4}, Corner{"@tl", 4, 4}}) {
    // Filled, the icon would cover the badge if it made no room.
    const QImage icon = iconOf(QString("square.filled+minus") + at);
    EXPECT_GT(inked(icon, {x, y, 1, 1}), 0.4) << "the badge " << at;
    EXPECT_EQ(inked(icon, {x, y - 2, 1, 1}), 0.0) << "above it " << at;
    EXPECT_EQ(inked(icon, {x, y + 2, 1, 1}), 0.0) << "below it " << at;
    EXPECT_EQ(inked(icon, {11, 11, 2, 2}), 1.0) << "the icon " << at;
  }
}

TEST(PhIconProviderTest, AStruckOneHasALineThroughItWithRoomAroundIt) {
  const QImage icon = iconOf("square.filled+off");
  EXPECT_EQ(icon.pixelColor(kSize / 2, kSize / 2).alpha(), 255);
  EXPECT_EQ(icon.pixelColor(kSize / 2 + 8, kSize / 2 - 8).alpha(), 0);
  EXPECT_EQ(icon.pixelColor(kSize / 2 + 20, kSize / 2 - 20).alpha(), 255);
}

TEST(PhIconProviderTest, WhatIsNotAnIconIsToldApart) {
  for (const char *name : {"plus", "keyframe.filled", "keyframe+plus",
                           "search+plus@tl", "volume+off"})
    EXPECT_TRUE(PhIconProvider::isIcon(name)) << name;
  for (const char *name :
       {"", "no-such-icon", "plus+no-such-icon", "plus+", "keyframe.round",
        "search+plus@top", "../icons/plus"})
    EXPECT_FALSE(PhIconProvider::isIcon(name)) << name;
}

// One that is named and not bundled shows as nothing.
TEST(PhIconProviderTest, EveryIconThePanelsNameIsBundled) {
  // What a name is chosen from goes on in lines that begin with the choice.
  const QString value = R"re(((?:[^;\n]|\n\s*[:?])*))re";
  const QRegularExpression onButton(R"re(\b(?:iconName|icon|shape)\s*:)re" +
                                    value);
  const QRegularExpression inIcon(R"re(Icon \{[^{}]*?\bname\s*:)re" + value);
  const QRegularExpression noName(R"re([!=]==?\s*"[^"]*"|"")re");
  const QRegularExpression text(R"re("([a-z][^"]*)")re");
  int found = 0;
  for (const char *root : {":/src", ":/qt/qml/PhantomEditor"}) {
    QDirIterator files(root, {"*.qml"}, QDir::Files,
                       QDirIterator::Subdirectories);
    while (files.hasNext()) {
      const QString path = files.next();
      QFile file(path);
      ASSERT_TRUE(file.open(QIODevice::ReadOnly));
      const QString source = QString::fromUtf8(file.readAll());
      if (path.startsWith(":/src"))
        EXPECT_FALSE(source.contains("image://phicon"))
            << path.toStdString() << " writes out what PhIcon does";
      for (const auto *form : {&onButton, &inIcon})
        for (const auto &named : form->globalMatch(source))
          for (const auto &name :
               text.globalMatch(named.captured(1).remove(noName))) {
            ++found;
            EXPECT_TRUE(PhIconProvider::isIcon(name.captured(1)))
                << path.toStdString() << " names '"
                << name.captured(1).toStdString() << "'";
          }
    }
  }
  EXPECT_GT(found, 100) << "the files were not read";
}
