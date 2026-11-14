#include <PhEditor.hpp>
#include <PhEditorPlugin.hpp>

// The editor module PhEditorExtensionsTest loads: says on the editor itself
// that its initialize and finalize ran, with the editor it was handed.
class PhTestEditorModule : public PhEditorPlugin {
public:
  bool initialize(PhEditor &editor) override {
    _editor = &editor;
    editor.setProperty("phTestEditorModule", "initialized");
    return true;
  }
  void finalize() override {
    _editor->setProperty("phTestEditorModule", "finalized");
  }

private:
  PhEditor *_editor = nullptr;
};

PH_REGISTER_EDITOR_PLUGIN(PhTestEditorModule)
