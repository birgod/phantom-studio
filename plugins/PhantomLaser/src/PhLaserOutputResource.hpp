#pragma once

#include <resource/device/PhDeviceResource.hpp>
#include "PhLaserLines.hpp"
#include "PhLaserPlan.hpp"
#include "PhLaserSafety.hpp"

#include <cstdint>
#include <memory>
#include <string>
#include <vector>

enum class PhLaserProtocol : uint8_t {
  Simulated, // no projector: to make and see a picture without one
  EtherDream,
  Idn,
};

// A show laser projector, as a device: it draws lines (the Laser Send node, or
// draw() from a script) over and over, as points a beam goes through.
//
// ⚠️ Light leaves it only while it is armed, which it never is of itself: not
// when a project is opened, and no longer once nothing uses it, or its address
// is another. It goes dark when whoever draws has said nothing for a second.
// All that is sent goes through PhLaserSafety last. None of this replaces the
// projector's own emergency stop, or someone who watches over it.
class PhLaserOutputResource : public PhDeviceResource {
public:
  struct Impl; // opaque, defined in the .cpp

private:
  std::shared_ptr<Impl> _impl;

public:
  PhLaserOutputResource();
  ~PhLaserOutputResource() override;

  PhLaserProtocol protocol() const;
  void setProtocol(PhLaserProtocol protocol);
  bool isNetworked() const;
  // The projector's address or name. Empty looks for the ones there are, and
  // the status says which.
  std::string host() const;
  void setHost(const std::string &host);
  // Takes the one that was found, when it is the only one.
  void useFound();
  // Which of an IDN unit's projectors, when it has several; 0 is its own
  // choice.
  int service() const;
  void setService(int service);

  bool armed() const;
  void setArmed(bool armed);
  // Dark at once, and no longer armed. An Ether Dream stays off until it is
  // armed again, whoever else would use it.
  void emergencyStop();

  // Of all light, 0 to 1.
  float brightness() const;
  void setBrightness(float brightness);
  std::vector<PhLaserZone> zones() const;
  void setZones(const std::vector<PhLaserZone> &zones);
  // How long a beam may stand still, in seconds; 0 is for ever.
  float standing() const;
  void setStanding(float seconds);

  PhVector2f size() const;
  void setSize(const PhVector2f &size);
  PhVector2f position() const;
  void setPosition(const PhVector2f &position);
  float turn() const;
  void setTurn(float degrees);
  bool mirrorX() const;
  void setMirrorX(bool mirror);
  bool mirrorY() const;
  void setMirrorY(bool mirror);

  // For a projector that looks at its wall from the side: where it points for
  // each corner of an upright square there, which is what the size and the
  // position above are of.
  PhVector2f topLeft() const;
  void setTopLeft(const PhVector2f &corner);
  PhVector2f topRight() const;
  void setTopRight(const PhVector2f &corner);
  PhVector2f bottomRight() const;
  void setBottomRight(const PhVector2f &corner);
  PhVector2f bottomLeft() const;
  void setBottomLeft(const PhVector2f &corner);
  void resetCorners();
  // For a wall that is not flat. The grid is how many columns and rows of
  // places there are, the point the one that is looked at, as its column from
  // the left and its row from the top, both from 1; the move is that point's.
  PhLaserWall wall() const;
  void setWall(const PhLaserWall &wall);
  PhVector2i wallGrid() const;
  void setWallGrid(const PhVector2i &grid);
  bool isWallRound() const;
  void setWallRound(bool isRound);
  PhVector2i wallPoint() const;
  void setWallPoint(const PhVector2i &point);
  PhVector2f wallMove() const;
  void setWallMove(const PhVector2f &move);
  // Flat again, with the same grid.
  void resetWall();
  // Draws phLaserGrid() in place of the picture, to set the points by; and the
  // frame no longer. ⚠️ It goes all across the square between the corners,
  // however small the picture is, and nobody has to go on drawing for it.
  bool showsGrid() const;
  void setShowsGrid(bool shows);
  // Draws phLaserFrame() where the picture is, in its place, to set the corners
  // by. ⚠️ Nobody has to go on drawing for that.
  bool showsFrame() const;
  void setShowsFrame(bool shows);

  int pointRate() const; // points a second
  void setPointRate(int rate);
  float lineStep() const;
  void setLineStep(float step);
  float jumpStep() const;
  void setJumpStep(float step);
  int cornerPoints() const;
  void setCornerPoints(int points);
  int endPoints() const;
  void setEndPoints(int points);
  int colorDelay() const;
  void setColorDelay(int points);

  // What `from` has drawn, in place of what it had before; told again and
  // again, as it may be gone otherwise. What several draw is one picture. From
  // any thread.
  void show(const void *from, std::shared_ptr<const PhLaserLines> lines);
  void takeBack(const void *from);

  // The picture as points, once through.
  std::shared_ptr<const PhLaserPlan> plan() const;
  // How often a second the beam goes through it.
  float refresh() const;
  // What of the plan would be sent, there and back: with the zones and without
  // the brightness, armed or not.
  std::vector<PhLaserPoint> preview() const;

  // The port in place of the protocol's; 0 is the protocol's. For a test.
  void setPort(int port);

protected:
  std::unique_ptr<Driver> openDriver(std::string &why) override;
  void onDisable() override;

private:
  void setCorner(PhVector2f PhLaserCorners::*corner, const PhVector2f &to,
                 const char *name);
  void changeWall(const PhLaserWall &wall);
  template <typename T> void change(T &field, const T &value, const char *name);
  template <typename T> T get(const T &field) const;
};
