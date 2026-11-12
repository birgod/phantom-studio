#include "PhFitWarpToScanCommand.hpp"
#include "PhGrayCode.hpp"
#include "PhLayer.hpp"
#include "PhLog.hpp"
#include "PhReflection.hpp"
#include "PhSetPropertyCommand.hpp"
#include "PhStructuredLightResource.hpp"
#include "PhWarpLayerComponent.hpp"
#include <cmath>

namespace {

// A warp left at its plain corners gets this many nodes. One already given more
// keeps what it was given.
constexpr int kColumns = 17;
constexpr int kRows = 11;

} // namespace

PhFitWarpToScanCommand::PhFitWarpToScanCommand(PhObject *component)
    : _component(component) {}

PhFitWarpToScanCommand::~PhFitWarpToScanCommand() = default;

void PhFitWarpToScanCommand::execute() {
  auto *warpComponent = dynamic_cast<PhWarpLayerComponent *>(_component.get());
  if (!warpComponent)
    return;
  if (!_set) {
    const auto scanner = warpComponent->getStructuredLight();
    if (!scanner.get()) {
      PH_LOG_WARN("Fit Warp To Scan: choose a Structured Light asset first.");
      return;
    }
    const PhProjectionSamples samples = scanner->getSamples();
    PhWarp2d warp = warpComponent->getWarp();
    const bool plain = warp.gridCols() <= 2 && warp.gridRows() <= 2;
    const int columns = plain ? kColumns : warp.gridCols();
    const int rows = plain ? kRows : warp.gridRows();
    const bool onModel = warpComponent->getScanFit() == PhWarpScanFit::ModelUv;
    std::vector<PhVector2f> grid =
        onModel ? phFitGridToSurface(scanner->getSurfacePoints(), samples,
                                     columns, rows)
                : phFitGridToProjection(samples, warpComponent->getScanRegion(),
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
}

void PhFitWarpToScanCommand::undo() {
  if (_set && _component.get())
    _set->undo();
}

PH_REGISTRATION {
  PhType<PhFitWarpToScanCommand>("FitWarpToScanCommand")
      .module("Command")
      .type_meta(PhMeta::Category, "Calibration")
      .base_class<PhCommand>()
      .type_meta("label", std::string("Fit Warp To Scan"))
      .constructor<PhObject *>()
      .params({"component"});
}
