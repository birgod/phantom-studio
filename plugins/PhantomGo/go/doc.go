// Package phantom is Go scripting for Phantom Studio.
//
// A script is a struct that embeds the engine type it extends:
//
//	package scripts
//
//	import "phantom/engine"
//
//	type Spinner struct {
//		engine.Component3d
//		// Degrees a second.
//		Speed float64 `ph:"export,min=0,max=360"`
//	}
//
//	func NewSpinner() *Spinner { return &Spinner{Speed: 90} }
//
//	func (s *Spinner) OnUpdate(deltaTime float64) {}
//
// The engine finds it by its name, its exported methods by theirs (OnUpdate is
// onUpdate there), and shows the fields tagged `ph:"export"`. What New<name>
// returns is what one starts as; without it, zeroes.
//
// Folders are packages: another folder's is imported by where it is,
// "project/assets/shared".
package phantom
