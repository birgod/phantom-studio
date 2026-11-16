#include "PhEngine.hpp"
#include "reflection/PhMeta.hpp"
#include "reflection/PhPropertyInfo.hpp"
#include "reflection/PhTypeInfo.hpp"
#include "reflection/PhTypeRegistry.hpp"

#include <string>
#include <utility>
#include <vector>

#include <gtest/gtest.h>

// The same processing comes as a processor asset (a stream that keeps coming,
// read from several places) and as a graph node (one picture handed to it).
// Both run the same cv/ code, so a setting both have must start the same: the
// two forms of one thing should not disagree about what it does by default.

namespace {

struct Pair {
  const char *node;
  const char *asset;
};

// Every setting the two share by name and type, with what each starts at.
std::vector<std::string> disagreements(const Pair &pair, size_t &compared) {
  std::vector<std::string> found;
  PhTypeInfo *nodeType = PhTypeRegistry::getTypeByName(pair.node);
  PhTypeInfo *assetType = PhTypeRegistry::getTypeByName(pair.asset);
  if (!nodeType || !assetType) {
    found.push_back(std::string("missing type ") +
                    (nodeType ? pair.asset : pair.node));
    return found;
  }
  PhVariant node = nodeType->create();
  PhVariant asset = assetType->create();
  void *nodeObject = node.getObjectRef().get();
  void *assetObject = asset.getObjectRef().get();
  for (const PhPropertyInfo &setting : assetType->getProperties()) {
    if (setting.isReadOnly() || setting.hasMetadata(PhMeta::RefType) ||
        setting.hasMetadata(PhMeta::RefElement) ||
        setting.metaBool(PhMeta::Transient))
      continue;
    PhPropertyInfo *other = nodeType->getProperty(setting.getName());
    if (!other || other->isReadOnly() || other->getType() != setting.getType())
      continue;
    ++compared;
    const std::string mine = setting.getValue(assetObject).toString();
    const std::string theirs = other->getValue(nodeObject).toString();
    if (mine != theirs)
      found.push_back(setting.getName() + ": " + pair.asset + " starts at " +
                      mine + ", " + pair.node + " at " + theirs);
  }
  return found;
}

} // namespace

TEST(PhProcessorForms, ANodeAndItsAssetStartTheSame) {
  ASSERT_TRUE(PhEngine::getInstance().initialize());
  const Pair pairs[] = {
      {"MattingNode", "MattingResource"},
      {"OpticalFlowNode", "OpticalFlowResource"},
      {"DetectFacesNode", "FaceTrackerResource"},
      {"DetectPeopleNode", "BodyTrackerResource"},
  };
  size_t compared = 0;
  for (const Pair &pair : pairs)
    for (const std::string &line : disagreements(pair, compared))
      ADD_FAILURE() << line;
  // Each pair has settings in common; comparing none would pass vacuously.
  EXPECT_GE(compared, 10u);
  PhEngine::getInstance().finalize();
}
