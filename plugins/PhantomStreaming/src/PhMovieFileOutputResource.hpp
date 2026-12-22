#pragma once

#include <core/PhDiagnostic.hpp>
#include <math/PhVector.hpp>
#include <resource/output/PhOutputResource.hpp>

#include <memory>
#include <string>

class PhMovieFileReport;

// A canvas recorded to a movie file, as a project resource: an MP4 of H.264
// (HEVC Main 10 when the output is HDR) with the audio bus as AAC.
//
// It records while an enabled Output shows a canvas on it: enabling the Output
// starts a take, disabling it ends one. Each take is a new file, and so is
// what follows a setting changed while recording.
//
// It records in real time: frames this machine cannot keep up with are
// dropped, and the status says how many.
class PhMovieFileOutputResource : public PhOutputResource {
public:
  PhMovieFileOutputResource();
  ~PhMovieFileOutputResource() override;

  std::unique_ptr<PhOutputTarget>
  createTarget(const PhOutputBinding &binding) override;

  PhVector2i defaultResolution() const override { return _resolution; }

  // Where takes go. Empty is the project's recordings folder.
  void setSaveDirectory(const std::string &directory);
  const std::string &saveDirectory() const { return _saveDirectory; }
  // What they are called: {name}, {date} and {time} are filled in.
  void setFileName(const std::string &pattern);
  const std::string &fileName() const { return _fileName; }
  void setResolution(const PhVector2i &resolution);
  PhVector2i resolution() const { return _resolution; }
  void setBitrate(int kbps);
  int bitrate() const { return _bitrateKbps; }

  // The take last written.
  std::string lastFile() const;
  PhDiagnostic status() const;

private:
  std::string _saveDirectory = "project://recordings";
  std::string _fileName = "{name} {date} {time}";
  PhVector2i _resolution{1920, 1080};
  int _bitrateKbps = 20000;
  std::shared_ptr<PhMovieFileReport> _report;
};
