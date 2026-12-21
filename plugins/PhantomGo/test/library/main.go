// What PhantomGoTest loads: the ways a Go library can disturb the process it
// is in, and be disturbed by the next one.
package main

/*
#include <stdint.h>

typedef double (*host_function)(double);
static double call_host(host_function f, double value) { return f(value); }
*/
import "C"

import (
	"runtime"
	"sync/atomic"
	"time"
)

type node struct{ value int }

var (
	total float64
	kept  []byte
	spun  atomic.Uint64
)

//export ph_abi_version
func ph_abi_version() C.uint32_t { return 1 }

// State of the library's own.
//
//export test_add
func test_add(value C.double) C.double {
	total += float64(value)
	return C.double(total)
}

//export test_call_host
func test_call_host(f C.host_function, value C.double) C.double {
	return C.call_host(f, value)
}

// A nil pointer, recovered from: 1 when it was.
//
//export test_nil
func test_nil() (recovered C.int) {
	defer func() {
		if recover() != nil {
			recovered = 1
		}
	}()
	var missing *node
	return C.int(missing.value) * 0
}

//export test_garbage
func test_garbage(count C.int) {
	for range int(count) {
		kept = make([]byte, 64<<10)
	}
}

// Collects while a goroutine runs that never lets go of its thread, which only
// a signal can stop: returns at all only when that signal arrives.
//
//export test_collect_against_spin
func test_collect_against_spin() {
	started := make(chan struct{})
	go func() {
		close(started)
		n := uint64(1)
		// No call and no check that would let the collector in, for longer
		// than the test waits.
		for i := uint64(0); i < 1<<36; i++ {
			n = n*31 + i
		}
		spun.Store(n)
	}()
	<-started
	time.Sleep(time.Millisecond)
	runtime.GC()
}

func main() {}
