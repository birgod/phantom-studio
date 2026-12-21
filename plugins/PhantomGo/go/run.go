package phantom

// #include "abi.h"
import "C"

import (
	"bufio"
	"context"
	"fmt"
	"log"
	"os"
	"runtime"
	"strings"
	"sync"
	"unsafe"
)

// Go runs function on a goroutine of its own, as the go statement does, except
// that a panic in it is logged. ⚠️ One in a plain go statement ends the editor.
func Go(function func()) {
	go func() {
		defer report()
		function()
	}()
}

// How long a script runs, for its Context.
type life struct {
	mutex   sync.Mutex
	current context.Context
	cancel  context.CancelFunc
	endings map[*ending]bool
}

// What a script's context, and any made from it, says it is of.
type lifeKey struct{}

// What is done as a script stops, before the engine goes on.
type ending struct{ run func() }

func (l *life) atEnd(run func()) (forget func()) {
	l.mutex.Lock()
	defer l.mutex.Unlock()
	each := &ending{run}
	if l.endings == nil {
		l.endings = map[*ending]bool{}
	}
	l.endings[each] = true
	return func() {
		l.mutex.Lock()
		defer l.mutex.Unlock()
		delete(l.endings, each)
	}
}

func (l *life) context() context.Context {
	l.mutex.Lock()
	defer l.mutex.Unlock()
	if l.current == nil {
		l.current, l.cancel = context.WithCancel(context.WithValue(context.Background(), lifeKey{}, l))
	}
	return l.current
}

// One started again gets a context of its own.
func (l *life) start() {
	l.mutex.Lock()
	defer l.mutex.Unlock()
	if l.current != nil && l.current.Err() != nil {
		l.current = nil
	}
}

func (l *life) stop() {
	l.context()
	l.cancel()
	l.mutex.Lock()
	endings := l.endings
	l.endings = nil
	l.mutex.Unlock()
	for each := range endings {
		each.run()
	}
}

type level int

const (
	levelWarning level = 2
	levelError   level = 3
)

// The engine's log is one for every language, so the message says whose it is.
func logAt(severity level, file string, line int, message string) {
	text := C.CString("Go: " + message)
	defer C.free(unsafe.Pointer(text))
	if file == "" {
		C.ph_host_log(C.int32_t(severity), text)
		return
	}
	place := C.CString(file)
	defer C.free(unsafe.Pointer(place))
	C.ph_host_log_at(C.int32_t(severity), place, C.int32_t(line), text)
}

// Deferred around everything of a script's that is called: a panic becomes an
// entry in the log, at its line.
func report() {
	if cause := recover(); cause != nil {
		file, line := scriptPlace()
		logAt(levelError, file, line, fmt.Sprintf("script panicked: %v", cause))
	}
}

// Files that were compiled under another name than their own, by that name
// (generate).
var sources = map[string]string{}

// Sources is called by generated code.
func Sources(files map[string]string) {
	for compiled, file := range files {
		sources[compiled] = file
	}
}

// Where in the project's scripts the panic being recovered was raised.
func scriptPlace() (string, int) {
	pcs := make([]uintptr, 64)
	frames := runtime.CallersFrames(pcs[:runtime.Callers(3, pcs)])
	for {
		frame, more := frames.Next()
		// Built with -trimpath, so a file is named after its module.
		if file, ok := strings.CutPrefix(frame.File, "project/"); ok {
			if own, renamed := sources[file]; renamed {
				file = own
			}
			return file, frame.Line
		}
		if !more {
			return "", 0
		}
	}
}

// The process's own streams, which a file nobody holds any more would close.
var processStreams = [...]*os.File{os.Stdout, os.Stderr}

// What a script prints goes to the engine's log: an editor has no terminal
// anyone is looking at.
func redirectOutput() {
	for stream, file := range []**os.File{&os.Stdout, &os.Stderr} {
		reader, writer, err := os.Pipe()
		if err != nil {
			continue
		}
		*file = writer
		go func() {
			lines := bufio.NewReader(reader)
			for {
				text, err := lines.ReadString('\n')
				if text != "" {
					line := C.CString(text)
					C.ph_host_output(C.int32_t(stream), line)
					C.free(unsafe.Pointer(line))
				}
				if err != nil {
					return
				}
			}
		}()
	}
	// It kept the stream it found, and writes the time the engine's log has.
	log.SetOutput(os.Stderr)
	log.SetFlags(0)
}
