#include "command/calibration/PhFitWarpToScanCommand.hpp"

#include "calibration/PhGrayCode.hpp"
#include "command/property/PhSetPropertyCommand.hpp"
#include "core/PhLog.hpp"
#include "reflection/PhReflection.hpp"
#include "resource/calibration/PhStructuredLightResource.hpp"
#include "scene/composite/PhLayer.hpp"
#include "scene/composite/components/PhWarpLayerComponent.hpp"

#include <cmath>

namespace {

// A warp left at its plain corners gets this many nodes. One already given more
// keeps what it was given.
constexpr int kColumns = 17;
constexpr int kRows = 11;

} // namespace

PhFitWarpToScanCommand::PhFitWarpToScanCommand(PhObject *procedure,
                                               PhObject *target)
    : _procedure(procedure), _component(target) {}

PhFitWarpToScanCommand::~PhFitWarpToScanCommand() = default;

void PhFitWarpToScanCommand::execute() {
  auto *warpComponent = dynamic_cast<PhWarpLayerComponent *>(_component.get());
  auto *scanner = dynamic_cast<PhStructuredLightResource *>(_procedure.get());
  if (!warpComponent || !scanner)
    return;
  if (!_set) {
    const PhProjectionSamples samples = scanner->getSamples();
    PhWarp2d warp = warpComponent->getWarp();
    const bool plain = warp.gridCols() <= 2 && warp.gridRows() <= 2;
    const int columns = plain ? kColumns : warp.gridCols();
    const int rows = plain ? kRows : warp.gridRows();
    const bool onModel = scanner->getWarpFit() == PhWarpScanFit::ModelUv;
    std::vector<PhVector2f> grid =
        onModel ? phFitGridToSurface(scanner->getSurfacePoints(), samples,
                                     columns, rows)
                : phFitGridToProjection(samples, scanner->getWarpRegion(),
                                        columns, rows);
    if (grid.empty()) {
      PH_LOG_WARN(
          "Fit Warp To Scan: {}.",
          onModel ? "nothing has been baked: Bake Scan To UV, on the projector"
                  : "the scan has nothing to fit to");
      return;
    }
    if (const PhLayer *node = warpComponent->getLayer()) {
      const PhVector2f &size = node->size();
      if (std::abs(size.x() - samples.pictureWidth) > 1.0f ||
          std::abs(size.y() - samples.pictureHeight) > 1.0f)
        PH_LOG_WARN("Fit Warp To Scan: this layer is {:.0f} x {:.0f} and the "
                    "picture scanned {} x {}: it comes out right only if the "
                    "layer fills a canvas of that size.",
                    size.x(), size.y(), samples.pictureWidth,
                    samples.pictureHeight);
    }
    warp.setMode(PhWarpMode::Warp);
    warp.setGridRaw(PhVector2i(columns, rows));
    warp.setControlPoints(std::move(grid));
    _set = std::make_unique<PhSetPropertyCommand>(
        warpComponent, "warp", PhVariant(std::make_shared<PhWarp2d>(warp)));
  }
  _set->execute();
  _previousTarget = scanner->getAppliedTo();
  scanner->setAppliedTo(warpComponent->getId());
}

void PhFitWarpToScanCommand::undo() {
  if (!_set || !_component.get())
    return;
  _set->undo();
  if (auto *scanner =
          dynamic_cast<PhStructuredLightResource *>(_procedure.get()))
    scanner->setAppliedTo(_previousTarget);
}

PH_REGISTRATION {
  PhType<PhFitWarpToScanCommand>("FitWarpToScanCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Calibration")
      .base_class<PhCommand>()
      .type_meta("label", std::string("Fit Warp To Scan"))
      .constructor<PhObject *, PhObject *>()
      .params({"procedure", "target"});
}
