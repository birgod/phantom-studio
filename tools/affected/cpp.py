"""As much of C++ as judging a change takes."""

import difflib
import re

COMMENT = re.compile(r'"(?:\\.|[^"\\\n])*"|//[^\n]*|/\*.*?\*/', re.DOTALL)
TOKEN = re.compile(r'"(?:\\.|[^"\\\n])*"|\'(?:\\.|[^\'\\\n])+\'|[{}();]|[^{}();"\']+|.',
                   re.DOTALL)
SCOPE = re.compile(r"\b(class|struct|union|enum|namespace|extern)\b")


def without_comments(text: str) -> list[str]:
    """Its lines, those that said nothing else empty."""
    def blank(match: re.Match) -> str:
        found = match[0]
        return found if found[0] == '"' else "\n" * found.count("\n")
    return [line.strip() for line in COMMENT.sub(blank, text).split("\n")]


def is_same(before: str, now: str) -> bool:
    """But for comments and empty lines."""
    return (list(filter(None, without_comments(before))) ==
            list(filter(None, without_comments(now))))


def declaration_places(lines: list[str]) -> set[int]:
    """The lines after which another declaration can stand: between those of a
    file, a namespace or a class, not in a function or half-way through one."""
    found, scopes, parens, said, line = {0}, [], 0, "", 1
    for token in TOKEN.findall("\n".join(lines)):
        if token == "{":
            scopes.append(parens == 0 and bool(SCOPE.search(said)))
            said = ""
        elif token == "}":
            if scopes:
                scopes.pop()
            said = ""
        elif token == ";":
            said = ""
        elif token in "()":
            parens += 1 if token == "(" else -1
            said += token
        else:
            for part in re.split(r"(\n)", token):
                if part != "\n":
                    said += part
                    continue
                whole = said.strip()
                if (all(scopes) and parens == 0 and
                        (not whole or whole.startswith("#") or
                         whole.endswith((",", "public:", "protected:", "private:")))):
                    found.add(line)
                    if whole.startswith("#"):
                        said = ""
                line += 1
    return found


def only_declares_more(before: str, now: str) -> bool:
    """Whether all that changed in a header is that there is more of it. What
    that does, it does where it is used, which changed as well."""
    old = [line for line in without_comments(before) if line]
    new = [line for line in without_comments(now) if line]
    changes = [c for c in difflib.SequenceMatcher(None, old, new, autojunk=False)
               .get_opcodes() if c[0] != "equal"]
    if any(tag != "insert" for tag, *_ in changes):
        return False
    places = declaration_places(old)
    return all(a in places for _, a, *_ in changes)
