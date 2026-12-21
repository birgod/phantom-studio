package phantom

// #include "abi.h"
import "C"

import (
	"context"
	"runtime"
	"unsafe"
)

// A handle the engine gave this side. The engine watches the object through it
// and answers for one that is gone, so a script may keep one as long as it
// likes; it goes back when the collector finds nobody holds it.
type ref struct {
	pointer unsafe.Pointer
	script  uint64 // the instance of this library's it runs, when there is one
}

func adopt(pointer unsafe.Pointer) *ref {
	if pointer == nil {
		return nil
	}
	held := &ref{pointer: pointer}
	runtime.AddCleanup(held, func(pointer unsafe.Pointer) { C.ph_host_release(pointer) }, pointer)
	return held
}

// A handle of its own to one the engine only lent.
func retain(pointer unsafe.Pointer) *ref {
	if pointer == nil {
		return nil
	}
	return adopt(C.ph_host_retain(pointer))
}

// Object is something of the engine's: what every type of phantom/engine is
// underneath. The zero Object is none.
//
// Those types have the members the engine has. What is only known by name -- a
// member of a script in another language -- is reached by the engine's name for
// it: o.Get("position").
type Object struct {
	ref      *ref
	typeName string
	life     *life // of the script an object carries, when it is that script's
}

// TypeName is the engine's name for what it is, which may be more than the type
// it was handed over as.
func (o Object) TypeName() string {
	if o.ref != nil {
		defer runtime.KeepAlive(o.ref)
		if name := C.ph_host_type_name(o.ref.pointer); name != nil {
			defer C.ph_host_free_string(name)
			return C.GoString(name)
		}
	}
	return o.typeName
}

// Id is what a scene and an asset know it by.
func (o Object) Id() string { return Text(o.Get("id")) }

func (o Object) Name() string { return Text(o.Get("name")) }

func (o Object) SetName(name string) { o.Set("name", name) }

// IsAlive is false for none, and once the engine's object is gone. A script
// that keeps one asks before using it.
func (o Object) IsAlive() bool {
	if o.ref == nil {
		return false
	}
	defer runtime.KeepAlive(o.ref)
	return C.ph_host_is_alive(o.ref.pointer) != 0
}

// Is says whether two are the same object. == compares handles, of which every
// read gives another.
func (o Object) Is(other Object) bool {
	if o.ref == nil || other.ref == nil {
		return o.ref == other.ref
	}
	defer runtime.KeepAlive(o.ref)
	defer runtime.KeepAlive(other.ref)
	return C.ph_host_key(o.ref.pointer) == C.ph_host_key(other.ref.pointer)
}

// Get reads a property; nil when there is none of that name.
func (o Object) Get(name string) any {
	if o.ref == nil {
		return nil
	}
	defer runtime.KeepAlive(o.ref)
	kind, member := C.CString(o.typeName), C.CString(name)
	defer C.free(unsafe.Pointer(kind))
	defer C.free(unsafe.Pointer(member))
	return takeFromHost(C.ph_host_get(o.ref.pointer, kind, member))
}

// Set writes a property, and says whether the engine took it.
func (o Object) Set(name string, value any) bool {
	if o.ref == nil {
		return false
	}
	defer runtime.KeepAlive(o.ref)
	kind, member := C.CString(o.typeName), C.CString(name)
	defer C.free(unsafe.Pointer(kind))
	defer C.free(unsafe.Pointer(member))
	wire := toWire(value)
	defer freeWire(wire)
	return C.ph_host_set(o.ref.pointer, kind, member, wire) != 0
}

// Call calls a method.
func (o Object) Call(name string, args ...any) any {
	if o.ref == nil {
		return nil
	}
	defer runtime.KeepAlive(o.ref)
	kind, member := C.CString(o.typeName), C.CString(name)
	defer C.free(unsafe.Pointer(kind))
	defer C.free(unsafe.Pointer(member))
	items, count := blockOf(args)
	defer freeWire(C.PhScriptValue{items: items, count: count})
	return takeFromHost(C.ph_host_call(o.ref.pointer, kind, member, items, count))
}

// Context ends when the script stops: what a goroutine it started watches. A
// rebuild leaves the goroutines of the old scripts running, and this is how
// they hear. Of any other object it never ends.
func (o Object) Context() context.Context {
	if o.life == nil {
		return context.Background()
	}
	return o.life.context()
}

// Create makes an engine object of a type, from its constructor's arguments.
func Create(typeName string, args ...any) any {
	kind := C.CString(typeName)
	defer C.free(unsafe.Pointer(kind))
	items, count := blockOf(args)
	defer freeWire(C.PhScriptValue{items: items, count: count})
	return takeFromHost(C.ph_host_create(kind, items, count))
}

// The object the engine lent, by its own account of what it is.
func hostObject(pointer unsafe.Pointer) Object {
	held := retain(pointer)
	if held == nil {
		return Object{}
	}
	object := Object{ref: held}
	if name := C.ph_host_type_name(pointer); name != nil {
		object.typeName = C.GoString(name)
		C.ph_host_free_string(name)
	}
	return object
}
