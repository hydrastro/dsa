"""Maintain the DSA shared-library symbol list from the installed headers."""
import argparse
import os
from pathlib import Path
import re
import shlex
import subprocess
import sys

ROOT = Path(__file__).resolve().parents[1]
LIST = ROOT / "tools" / "exports.txt"


def declared():
    names = set()
    for path in (ROOT / "include").rglob("*.h"):
        text = re.sub(r"/\*.*?\*/", " ", path.read_text(encoding="utf-8"), flags=re.S)
        # Exclude preprocessor bodies and callback return types such as
        # ds_status_t (*step)(...). Public functions have ordinary prototypes.
        text = re.sub(r"^\s*#.*$", "", text.replace("\\\n", " "), flags=re.M)
        names.update(re.findall(r"\b(ds_\w+)\s*\((?!\s*\*)", text))
        names.update(re.findall(r"\bextern\s+const\s+\w+\s+(ds_\w+)\s*;", text))
    if not names or any(name.startswith("ds__") for name in names):
        raise ValueError("empty API or private name in public headers")
    return sorted(names)


def compare(label, expected, actual):
    missing = sorted(set(expected) - set(actual))
    extra = sorted(set(actual) - set(expected))
    if missing or extra:
        for name in missing:
            print(label + " missing " + name, file=sys.stderr)
        for name in extra:
            print(label + " unexpected " + name, file=sys.stderr)
        raise ValueError(label + " disagrees with " + LIST.name)


def main():
    parser = argparse.ArgumentParser(description=__doc__)
    actions = parser.add_subparsers(dest="action", required=True)
    actions.add_parser("refresh")
    actions.add_parser("check").add_argument("library")
    args = parser.parse_args()
    names = declared()
    if args.action == "refresh":
        LIST.write_text("\n".join(names) + "\n", encoding="ascii")
        return
    expected = LIST.read_text(encoding="ascii").splitlines()
    if expected != sorted(set(expected)):
        raise ValueError("symbol list must be sorted and unique")
    compare("headers", expected, names)
    nm = shlex.split(os.environ.get("NM", "nm"))
    output = subprocess.check_output(
        nm + ["-D", "--defined-only", "-P", args.library], text=True)
    compare("ELF library", expected,
            [line.split()[0] for line in output.splitlines() if line.strip()])
    print("All {} public symbols match the headers and shared library.".format(len(names)))


if __name__ == "__main__":
    try:
        main()
    except (OSError, ValueError, subprocess.CalledProcessError) as error:
        sys.exit("dsa exports: " + str(error))
