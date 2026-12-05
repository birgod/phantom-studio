#pragma once

#include "core/PhDiagnostic.hpp"
#include "core/PhRef.hpp"
#include "reflection/PhApi.hpp"
#include "resource/PhResource.hpp"

#include <memory>
#include <string>
#include <vector>

class PhDatabaseResource;
class PhSensorSourceResource;

// Writes every sample of a device's sensors to a table of a Database asset,
// as it comes: a row per sample with when it was taken (Unix time in
// nanoseconds), the device, the sensor, its kind and its fields as JSON --
// an IMU's accelx..gyroz, a pose's x..qw, a tag's uid, a device's Values. A
// kind without fields (a camera's pictures) is left out, and said so; those
// go to a Sensor Recorder's file.
//
// The table is made when it is not there: (time_ns, device, sensor, kind,
// data). The rows go through the asset's insert(), so they are written
// together and wait while the database is not connected.
class PH_API PhSensorLoggerResource : public PhResource {
public:
  struct Impl;

private:
  std::shared_ptr<Impl> _impl;

public:
  PhSensorLoggerResource();
  ~PhSensorLoggerResource() override;

  PhRef<PhSensorSourceResource> getDevice() const;
  void setDevice(PhRef<PhSensorSourceResource> device);
  PhRef<PhDatabaseResource> getDatabase() const;
  void setDatabase(PhRef<PhDatabaseResource> database);
  std::string getTable() const;
  void setTable(const std::string &table);
  // The sensors logged, by name; empty is every one that has fields.
  std::vector<std::string> getSensors() const;
  void setSensors(const std::vector<std::string> &sensors);

  bool isLogging() const;
  void setLogging(bool logging);
  void startLogging();
  void stopLogging();

  PhDiagnostic getStatus() const;
};
