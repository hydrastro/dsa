#!/usr/bin/env python3
"""Resolve DSA implementation dependencies and bundle public declarations."""

import os
from pathlib import Path
import re
import subprocess
import sys


MANIFEST = Path("tools/modules.txt")
SOURCES = {p.relative_to("src").with_suffix("").as_posix()
           for group in ("core", "structures", "algorithms")
           for p in (Path("src") / group).glob("*.c")}
# Additional translation units share the main public header.
HEADERS = {"algorithms/crc32c": "algorithms/hash",
           "structures/graph_pq": "structures/graph",
           "structures/unicode_runtime": "structures/str_unicode"}
INCLUDE = re.compile(r'^#include <(dsa(?:/\w+/\w+|\w*)\.h)>\s*(?:/\*.*\*/)?\s*$')


def symbols(directory):
    """Read each translation unit independently. Never run target code."""
    definitions = {}
    undefined = {m: set() for m in SOURCES}
    root = Path(directory) / "obj"
    for module in sorted(SOURCES):
        path = root / (module + ".o")
        data = subprocess.check_output(
            [os.environ.get("NM", "nm"), "-g", "-P", str(path)], text=True)
        for line in data.splitlines():
            name, kind = line.split()[:2]
            if kind in ("U", "w", "v"):
                undefined[module].add(name)
            elif kind in ("B", "D", "R", "T", "S", "C", "G", "W", "V"):
                if name in definitions:
                    raise ValueError("duplicate symbol " + name)
                definitions[name] = module
    return {m: {definitions[s] for s in names if s in definitions} - {m}
            for m, names in undefined.items()}


def generate(directories):
    if not directories:
        raise ValueError("supply at least one full object directory")
    graph = {m: set() for m in SOURCES}
    for directory in directories:
        for module, dependencies in symbols(directory).items():
            graph[module].update(dependencies)
    # Keep public selections complete even when the linker can omit an
    # unused archive member.
    graph["algorithms/hash"].add("algorithms/crc32c")
    graph["structures/graph"].add("structures/graph_pq")
    return graph


def manifest():
    graph = {}
    for line in MANIFEST.read_text().splitlines():
        if line and not line.startswith("#"):
            module, *deps = line.split()
            graph[module] = set(deps)
    if graph.keys() != SOURCES or any(d - SOURCES for d in graph.values()):
        raise ValueError("module list out of date, regenerate tools/modules.txt")
    return graph


def select(names):
    graph = manifest()
    short = {}
    for module in graph:
        short.setdefault(module.split("/")[1], []).append(module)
    requested = names.replace(",", " ").split()
    if not requested:
        raise ValueError("empty module selection")
    # Native octets and compiler width constants can eliminate every
    # reference to the out-of-line width and octet helpers on the build host.
    todo = ["core/platform", "core/version"]
    for name in requested:
        if name in graph:
            todo.append(name)
        elif len(short.get(name, ())) == 1:
            todo.append(short[name][0])
        else:
            raise ValueError("unknown or ambiguous module " + repr(name))
    selected = set()
    while todo:
        module = todo.pop()
        if module not in selected:
            selected.add(module)
            todo.extend(graph[module] - selected)
    return sorted(selected)


def header(path, names):
    selected = select(names) if names else sorted(SOURCES)
    seen = set()
    lines = ["/* DSA public declarations. Link the matching library. */",
             "#ifndef DSA_SINGLE_H", "#define DSA_SINGLE_H", ""]

    def expand(name):
        if name in seen:
            return
        seen.add(name)
        lines.append("/* " + name + " */")
        for line in (Path("include") / name).read_text(encoding="utf-8").splitlines():
            match = INCLUDE.fullmatch(line)
            if match:
                expand(match[1])
            else:
                lines.append(line)
        lines.append("")

    for module in selected:
        lines.append("#define DSA_MODULE_" + module.upper().replace("/", "_") + " 1")
    if names:
        for module in selected:
            expand("dsa/" + HEADERS.get(module, module) + ".h")
    else:
        expand("dsa.h")
    lines.append("#endif /* DSA_SINGLE_H */")
    output = Path(path)
    output.parent.mkdir(parents=True, exist_ok=True)
    data = "\n".join(lines) + "\n"
    if not output.exists() or output.read_text(encoding="utf-8") != data:
        tmp = output.with_name(output.name + "." + str(os.getpid()))
        tmp.write_text(data, encoding="utf-8")
        tmp.replace(output)


def main(action, *args):
    if action == "select":
        print(" ".join(select(" ".join(args))))
    elif action == "header":
        header(args[0], " ".join(args[1:]))
    elif action == "refresh":
        graph = generate(args)
        lines = ["# Module followed by its direct implementation dependencies."]
        for module in sorted(graph):
            lines.append(" ".join([module] + sorted(graph[module])))
        MANIFEST.write_text("\n".join(lines) + "\n")
    elif action == "check":
        graph = generate(args)
        known = manifest()
        missing = [m + " needs " + dep for m in sorted(graph)
                   for dep in sorted(graph[m] - known[m])]
        if missing:
            raise ValueError("\n".join(missing))
        print("All " + str(len(graph)) + " module dependency lists cover this build.")
    else:
        raise ValueError("expected select, header, refresh or check")


if __name__ == "__main__":
    try:
        main(*sys.argv[1:])
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit("dsa modules: " + str(error))
