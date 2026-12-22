#include <PhEditor.hpp>
#include <PhEditorPlugin.hpp>

// The editor module PhEditorExtensionsTest loads: says on the editor itself
// that its initialize and finalize ran, with the editor it was handed. Asked to
// (phTestEditorModulePanel), it gives a panel of its own that reads it.
class PhTestEditorModule : public PhEditorPlugin {
public:
  bool initialize(PhEditor &editor) override {
    _editor = &editor;
    editor.setProperty("phTestEditorModule", "initialized");
    if (editor.property("phTestEditorModulePanel").toBool())
      editor.registerPanel({"Test.module",
                            "Module",
                            "qrc:/none.qml",
                            {},
                            {{"testModuleModel", &_model}}});
    return true;
  }
  void finalize() override {
    _editor->setProperty("phTestEditorModule", "finalized");
  }

private:
  PhEditor *_editor = nullptr;
  QObject _model;
};

PH_REGISTER_EDITOR_PLUGIN(PhTestEditorModule)
