"""The tests of a build tree as ctest has them, by the program that runs them."""

import json
import os
import subprocess
from dataclasses import dataclass, field
from pathlib import Path


@dataclass
class Program:
    command: list[str]  # of the whole program: without a case's filter
    directory: str
    environment: dict[str, str] = field(default_factory=dict)
    serial: bool = False
    tests: list[str] = field(default_factory=list)
    cases: list[list[str]] = field(default_factory=list)  # their commands


def read(root: Path, build: Path) -> dict[str, Program]:
    """By the path of the program from the repository, or its name outside."""
    shown = subprocess.run(["ctest", "--show-only=json-v1"], cwd=build, check=True,
                           capture_output=True, text=True).stdout
    programs: dict[str, Program] = {}
    for test in json.loads(shown)["tests"]:
        if not test.get("command"):
            raise SystemExit(f"{test['name']} is not built: build first")
        command = [a for a in test["command"] if not a.startswith("--gtest_")]
        name = command[0]
        if name.startswith(f"{root}{os.sep}"):
            name = os.path.relpath(name, root)
        properties = {p["name"]: p["value"] for p in test["properties"]}
        if properties.get("DISABLED"):
            continue
        program = programs.setdefault(name, Program(
            command, properties.get("WORKING_DIRECTORY", str(build))))
        for variable in properties.get("ENVIRONMENT", []):
            key, _, value = variable.partition("=")
            program.environment[key] = value
        for change in properties.get("ENVIRONMENT_MODIFICATION", []):
            key, _, value = change.partition("=")
            what, _, value = value.partition(":")
            if what != "path_list_prepend":
                raise SystemExit(f"{test['name']}: no support for {what}")
            program.environment[key] = value
        program.serial |= bool(properties.get("RUN_SERIAL"))
        program.tests.append(test["name"])
        program.cases.append(test["command"])
    return programs
