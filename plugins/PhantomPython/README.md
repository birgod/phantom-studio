# PhantomPython

Python scripting, bound from reflection.

## Dependencies

- pybind11 (BSD-3-Clause)
- CPython 3.15 (PSF-2.0) from python-build-standalone, carried in the bundle
  (`runtime/<platform>/`) on every platform, pip included. The licences of what
  it is built with (OpenSSL, SQLite, libffi, ...) go to
  `licenses/third_party/python/`. tkinter is not carried; on Linux, readline
  and curses load only where the system has ncurses (`libncursesw.so.6`).

## Packages

- A plugin's own: `[extensions.python] requirements` in its `plugin.toml`
  (see `plugins/README.md`), installed into its bundle at build time.
- A project's: the `packages` of the Python Packages settings (Project scope).
  pip installs them in the background into `.phantom/python/<platform>/` in the
  project, binary wheels only, and again only when the list changes. An export
  carries that folder, so the exported program does not install anything.
- Packages of a Python installed on the machine: the `installation` setting
  (User scope), the same version as the one carried.

## Build

```sh
cmake -B build -DPH_ENABLE_PYTHON=ON
```

- `-DPH_PYTHON_USE_SYSTEM=ON`: build against the system's Python instead of
  carrying one (default `OFF`). A plugin's `requirements` then install with that
  Python, and the bundle does not run without it.
