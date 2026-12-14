# PhantomPython

Python scripting, bound from reflection.

## Dependencies

- pybind11 (BSD-3-Clause)
- CPython 3.15 (PSF-2.0) from python-build-standalone, carried in the bundle
  (`runtime/<platform>/`) on every platform, pip included. The licences of what
  it is built with (OpenSSL, SQLite, libffi, ...) go to
  `licenses/third_party/cpython/`. tkinter is not carried; on Linux, readline
  and curses load only where the system has ncurses (`libncursesw.so.6`).

## Packages

- A plugin's own: `[extensions.python] requirements` in its `plugin.toml`
  (see `plugins/README.md`), installed into its bundle at build time.
- A project's: the editor's Packages panel, the Python Packages settings
  (Project scope), or `ScriptPackageServer` (`add` / `remove` / `update`,
  which an agent reaches too). pip locks the list into `pylock.<platform>.toml` (PEP 751) at
  the project root -- commit it -- and installs what the lock names, binary
  wheels only, into `.phantom/python/<platform>/` in the background. Another
  machine installs from the lock without working the versions out again; an
  export carries the folder and never runs pip. A version scripts already
  imported is replaced at the next start.
- Packages of a Python installed on the machine: the `installation` setting
  (User scope), the same version as the one carried.

## Build

```sh
cmake -B build -DPH_ENABLE_PYTHON=ON
```

- `-DPH_PYTHON_USE_SYSTEM=ON`: build against the system's Python instead of
  carrying one (default `OFF`). A plugin's `requirements` then install with that
  Python, and the bundle does not run without it.
