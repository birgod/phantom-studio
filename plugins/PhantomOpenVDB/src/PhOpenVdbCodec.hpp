#pragma once

#include <codec/volume/PhVolumeCodec.hpp>

// Volumes from OpenVDB's files. Of numbers it takes floats, doubles, whole
// numbers and what is only there or not; of colours, vectors of three; of a
// surface (a level set), how deep inside it a cell is. Points are left out.
//
// Cells that are whole ones of the file's, or several of them, are the exact
// mean of those. Anything else -- a grid that is turned, stretched or tapered,
// or one with other cells than the rest -- is sampled at a few places in each.
//
// A surface is made by OpenVDB's own mesher (dual contouring).
class PhOpenVdbCodec : public PhVolumeCodecInterface {
public:
  const char *name() const override { return "openvdb"; }
  const std::vector<std::string> &extensions() const override;
  bool describe(const std::string &path, PhVolumeContents &out,
                std::string &error) const override;
  bool read(const std::string &path, const PhVolumeRequest &request,
            PhVolumeCells &out, std::string &error) const override;
  bool surface(const std::string &path, const PhVolumeSurfaceRequest &request,
               PhVolumeSurface &out, std::string &error) const override;
};
