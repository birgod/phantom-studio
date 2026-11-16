#pragma once

#include <core/PhDiagnostic.hpp>
#include <scene/3d/PhComponent3d.hpp>

#include <memory>
#include <string>

// Moves the figure under its node with motion generated as it plays: each
// prompt given (`prompt`, or perform()) becomes the next part, continuing
// from where the motion is by then; with none waiting, `idlePrompt` keeps it
// moving. Put it on a figure made from a Kimodo motion (its BVH, which names
// the joints as Kimodo's skeleton has them), and retarget a character onto
// that figure.
//
// Generation runs in the background, a part ahead of where playing is
// (`lead`). Where it cannot keep up -- seconds of motion take longer than
// that to generate on a small GPU -- the figure holds its last pose until the
// next part arrives, and goes on from it.
class PhKimodoPerformerComponent3d : public PhComponent3d {
private:
  struct Impl;
  std::shared_ptr<Impl> _impl;

public:
  PhKimodoPerformerComponent3d();
  ~PhKimodoPerformerComponent3d() override;

  // Writing a prompt performs it next (a graph's Set Property can).
  const std::string &getPrompt() const;
  void setPrompt(const std::string &prompt);
  const std::string &getIdlePrompt() const;
  void setIdlePrompt(const std::string &prompt);
  double getSeconds() const;
  void setSeconds(double seconds);
  int getDiffusionSteps() const;
  void setDiffusionSteps(int steps);
  double getLead() const;
  void setLead(double seconds);
  int getSeed() const;
  void setSeed(int seed);

  // Queues `prompt` after the ones waiting.
  void perform(const std::string &prompt);
  // Forgets the prompts waiting.
  void clearQueue();

  int getQueued() const;
  PhDiagnostic getStatus() const;

  // Every performer's generation is let finish: the plugin is about to go.
  static void joinAll();

protected:
  void onStart() override;
  void onStop() override;
  void onUpdate(double deltaTime) override;
};
