# PhantomGo

Go scripting, compiled to a shared library the engine loads.

**In progress**: scripts build, run and reload. Signals, graph ports, typed engine members, packages and
exported projects do not work yet.

```go
package scripts

import "phantom/engine"

type Spinner struct {
	engine.Component3d
	// Degrees a second.
	Speed float64 `ph:"export,min=0,max=360"`
}

func NewSpinner() *Spinner { return &Spinner{Speed: 90} }

func (s *Spinner) OnUpdate(deltaTime float64) {}
```

- What `New<name>` returns is what a script starts as. Without it, zeroes.
- A folder is a package: `import "project/assets/shared"`.
- Start goroutines with `phantom.Go`, and end them on `s.Context()`. A panic in one started with a bare `go` ends the
  whole process, as does what Go calls a fatal error.
- Go cannot unload a library, so each rebuild keeps a few MB until the application restarts.

## Dependencies

- Go toolchain (not via Conan): `go` on the build machine and where scripts are compiled
- A C compiler for cgo there too: gcc or clang, on Windows MinGW's

## Build

```sh
cmake -B build -DPH_ENABLE_GO=ON
```

- Found from `GOROOT`, `PATH` or `/usr/local/go`. Without either tool the plugin is skipped.
