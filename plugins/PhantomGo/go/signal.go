package phantom

// #include "abi.h"
import "C"

import (
	"context"
	"fmt"
	"reflect"
	"runtime"
	"runtime/cgo"
	"sync"
	"unsafe"
)

// Signal is something an object tells, and who listens hears: one of the
// engine's (engine.SceneServerInstance().Opened()), or one a script declares as
// a field, which needs no tag:
//
//	// How hard it landed.
//	Landed phantom.Signal[float64]
//
// A script tells its own with s.Landed.Emit(force). One that carries nothing is
// a Signal[struct{}].
type Signal[E any] struct {
	object Object
	name   string
}

// SignalOf is the signal of an object by the engine's name for it: of a script
// in another language, say.
func SignalOf[E any](of Object, name string) Signal[E] {
	return Signal[E]{of, name}
}

// Connect has handler called with each event until ctx ends or the disconnect
// it returns is called. With the script's own Context() that is when the script
// stops; ⚠️ with one that never ends, the handler outlives a rebuild, and the
// old scripts go on hearing beside the new.
//
// It is called on the thread that tells.
func (s Signal[E]) Connect(ctx context.Context, handler func(event E)) (disconnect func()) {
	carried := reflect.TypeFor[E]()
	var complain sync.Once
	return connect(ctx, s.object, s.name, func(value any) {
		event, ok := into(carried, value)
		if !ok {
			complain.Do(func() {
				logAt(levelError, "", 0, fmt.Sprintf("%s carries a %T, not a %s", s.name, value, carried))
			})
			return
		}
		each, _ := event.Interface().(E)
		handler(each)
	})
}

// Emit tells everyone who is connected, on this goroutine. Only a script's own:
// the engine tells the engine's.
func (s Signal[E]) Emit(event E) {
	if s.object.ref == nil {
		return
	}
	defer runtime.KeepAlive(s.object.ref)
	name := C.CString(s.name)
	defer C.free(unsafe.Pointer(name))
	wire := toWire(event)
	defer freeWire(wire)
	C.ph_host_emit(s.object.ref.pointer, name, wire)
}

func (s *Signal[E]) bind(object Object, name string) { s.object, s.name = object, name }

func (*Signal[E]) carries() reflect.Type { return reflect.TypeFor[E]() }

// A script's field that is one.
type declaredSignal interface {
	bind(object Object, name string)
	carries() reflect.Type
}

var (
	declaredSignalType = reflect.TypeFor[declaredSignal]()
	nothingType        = reflect.TypeFor[struct{}]()
)

func connect(ctx context.Context, object Object, signal string, handler func(value any)) func() {
	if object.ref == nil || ctx.Err() != nil {
		return func() {}
	}
	name := C.CString(signal)
	defer C.free(unsafe.Pointer(name))
	held := cgo.NewHandle(func(value any) {
		// One being told as it is disconnected still arrives.
		if ctx.Err() == nil {
			handler(value)
		}
	})
	id := C.ph_host_connect(object.ref.pointer, name, C.uintptr_t(held))
	runtime.KeepAlive(object.ref)
	if id == 0 {
		return func() {} // the engine has said why
	}
	end := sync.OnceFunc(func() {
		name := C.CString(signal)
		defer C.free(unsafe.Pointer(name))
		C.ph_host_disconnect(object.ref.pointer, name, id)
		runtime.KeepAlive(object.ref)
	})
	// By the script itself as it stops, while what it listens to is there; any
	// other context ends on a goroutine of its own.
	forget := func() {}
	if script, ok := ctx.Value(lifeKey{}).(*life); ok {
		forget = script.atEnd(end)
	}
	stop := context.AfterFunc(ctx, end)
	return func() {
		stop()
		forget()
		end()
	}
}

//export ph_heard
func ph_heard(handler C.uintptr_t, event C.PhScriptValue) {
	defer report()
	cgo.Handle(handler).Value().(func(value any))(fromWire(&event, false))
}

// Called once, when the connection is over whichever way it ended -- at once
// when nothing was connected.
//
//export ph_unheard
func ph_unheard(handler C.uintptr_t) { cgo.Handle(handler).Delete() }
