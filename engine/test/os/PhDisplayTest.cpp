#include "os/PhDisplay.hpp"

#include <string>
#include <vector>

#include <gtest/gtest.h>

// Screens of one model answer to one name, and a rig is full of them: a pair of
// projectors, a wall of identical panels. What tells them apart is where they
// are plugged in. These pin the two rules built on that -- what a list of
// screens calls each one, and which screen a stored name and connector mean --
// without needing the desk of identical monitors they are about.
namespace {

PhDisplayInfo screen(uint32_t id, const std::string &name,
                     const std::string &port, const std::string &portLabel,
                     int x = 0, int y = 0) {
  PhDisplayInfo info;
  info.id = id;
  info.name = name;
  info.port = port;
  info.portLabel = portLabel;
  info.x = x;
  info.y = y;
  return info;
}

} // namespace

// A model attached once is called what it calls itself, as before connectors
// were known: nothing to tell apart, so nothing added.
TEST(PhDisplayTest, AModelAttachedOnceIsLabelledByItsName) {
  std::vector<PhDisplayInfo> displays = {
      screen(1, "DELL U2720Q", "p1", "DisplayPort 1"),
      screen(2, "LG ULTRAFINE", "p2", "HDMI")};
  PhDisplay::assignLabels(displays);
  EXPECT_EQ(displays[0].label, "DELL U2720Q");
  EXPECT_EQ(displays[1].label, "LG ULTRAFINE");
}

// ⚠️ The case this exists for: two of one model are two choices.
TEST(PhDisplayTest, TwoOfOneModelAreToldApartByTheirConnectors) {
  std::vector<PhDisplayInfo> displays = {
      screen(1, "DELL U2720Q", "p1", "DisplayPort 1"),
      screen(2, "DELL U2720Q", "p2", "DisplayPort 2"),
      screen(3, "LG ULTRAFINE", "p3", "HDMI")};
  PhDisplay::assignLabels(displays);
  EXPECT_EQ(displays[0].label, "DELL U2720Q (DisplayPort 1)");
  EXPECT_EQ(displays[1].label, "DELL U2720Q (DisplayPort 2)");
  EXPECT_EQ(displays[2].label, "LG ULTRAFINE");
}

// Two cards each have a "DisplayPort 1", and a platform may not name connectors
// at all. Where a screen sits on the desktop still tells them apart.
TEST(PhDisplayTest, WhereConnectorsDoNotTellThePositionDoes) {
  std::vector<PhDisplayInfo> displays = {
      screen(1, "DELL U2720Q", "p1", "DisplayPort 1", 0, 0),
      screen(2, "DELL U2720Q", "p2", "DisplayPort 1", 3840, 0),
      screen(3, "EPSON PJ", "p3", "", 0, 2160),
      screen(4, "EPSON PJ", "p4", "", 1920, 2160)};
  PhDisplay::assignLabels(displays);
  EXPECT_EQ(displays[0].label, "DELL U2720Q (at 0, 0)");
  EXPECT_EQ(displays[1].label, "DELL U2720Q (at 3840, 0)");
  EXPECT_EQ(displays[2].label, "EPSON PJ (at 0, 2160)");
  EXPECT_EQ(displays[3].label, "EPSON PJ (at 1920, 2160)");
}

// The connector decides between screens of one name.
TEST(PhDisplayTest, TheConnectorPicksWhichOfOneModel) {
  const std::vector<PhDisplayInfo> displays = {
      screen(1, "DELL U2720Q", "p1", "DisplayPort 1"),
      screen(2, "DELL U2720Q", "p2", "DisplayPort 2")};
  const PhDisplayInfo *found = PhDisplay::find(displays, "DELL U2720Q", "p2");
  ASSERT_NE(found, nullptr);
  EXPECT_EQ(found->id, 2u);
}

// A connector says where something is plugged in, not what. Another projector
// on that cable is not the one the show named.
TEST(PhDisplayTest, AConnectorAloneIsNotTheScreen) {
  const std::vector<PhDisplayInfo> displays = {
      screen(1, "LG ULTRAFINE", "p1", "DisplayPort 1")};
  EXPECT_EQ(PhDisplay::find(displays, "DELL U2720Q", "p1"), nullptr);
}

// The same screen moved to another connector is still found by its name.
TEST(PhDisplayTest, AScreenMovedToAnotherConnectorIsFoundByName) {
  const std::vector<PhDisplayInfo> displays = {
      screen(1, "LG ULTRAFINE", "p1", "HDMI"),
      screen(2, "DELL U2720Q", "p3", "DisplayPort 3"),
      screen(3, "DELL U2720Q", "p4", "DisplayPort 4")};
  const PhDisplayInfo *found = PhDisplay::find(displays, "DELL U2720Q", "p2");
  ASSERT_NE(found, nullptr);
  EXPECT_EQ(found->id, 2u) << "of several of the name, the first";
}

// No name is the primary display, which find() is not asked about.
TEST(PhDisplayTest, NoNameFindsNothing) {
  const std::vector<PhDisplayInfo> displays = {
      screen(1, "DELL U2720Q", "p1", "DisplayPort 1")};
  EXPECT_EQ(PhDisplay::find(displays, "", "p1"), nullptr);
}
