# PhantomGo

Go scripting, compiled to a shared library the engine loads.

```go
package scripts

import "phantom/engine"

type Spinner struct {
	engine.Component3d
	// Degrees a second.
	Speed float64 `ph:"export,min=0,max=360"`
}

func NewSpinner() *Spinner { return &Spinner{Speed: 90} }

func (s *Spinner) OnUpdate(deltaTime float64) {
	node := s.Node()
	turned := node.EulerAngles()
	turned.SetY(turned.Y() + s.Speed*deltaTime)
	node.SetEulerAngles(turned)
}
```

- What `New<name>` returns is what a script starts as. Without it, zeroes.
- `camera.Node3d` is a camera as what it derives from. The other way is asked:
  `camera, ok := phantom.As[engine.CameraComponent3d](component)`.
- A field `Landed phantom.Signal[float64]` is a signal of the script's: `s.Landed.Emit(2.5)`. Anyone's is heard with
  `Connect(s.Context(), func(force float64) { ... })`, until the script stops.
- A field `Jumper *Jumper` tagged `ph:"export"` is another script: the one that runs, nil while it does not.
- In a graph node, fields tagged `ph:"input"` and `ph:"output"` are pins, and those of type `phantom.Exec` exec pins.
- A folder is a package: `import "project/assets/shared"`.
- Modules are listed in the project's settings (Scripting > Go Package) or the Packages panel, not with `go get`: `go.mod`
  and `go.sum` at the project's folder are written from the list. Commit both. A folder of the project with a `go.mod`
  can be one, and a company's proxy can be named (its secret goes over https only).
- Start goroutines with `phantom.Go`, and end them on `s.Context()`. A panic in one started with a bare `go` ends the
  whole process, as does what Go calls a fatal error.
- Go cannot unload a library, so each rebuild keeps a few MB until the application restarts.

## Dependencies

- Go toolchain (not via Conan): `go` on the build machine and where scripts are compiled. An exported project carries
  its build and needs neither
- A C compiler for cgo there too: gcc or clang, on Windows MinGW's. Visual Studio's is not one Go can use
- Both are looked for on `PATH` and where their installers put them
- Completion and errors as you type, in the built-in editor and in others: `gopls`
  (`go install golang.org/x/tools/gopls@latest`). Scripting > Go Editor in the preferences names another command. In a folder
  whose name Go cannot import (spaces, Japanese), a script is completed but does not see the others beside it

## Build

```sh
cmake -B build -DPH_ENABLE_GO=ON
```

- Found from `GOROOT`, `PATH` or `/usr/local/go`. Without either tool the plugin is skipped.
