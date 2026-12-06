#!/usr/bin/env python3
# SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende
# SPDX-License-Identifier: Apache-2.0

"""
Prüft, ob jede Quelldatei den Lizenzvermerk trägt, und trägt ihn auf Wunsch nach (docs/lizenzen.md).

    tools/license/spdx_headers.py          fehlende Vermerke auflisten, Rückgabe 1 wenn welche fehlen
    tools/license/spdx_headers.py --fix    fehlende Vermerke eintragen

Betrachtet werden die Dateien im Git-Index. Einen Vermerk bekommen Quelltexte, Skripte, Build- und
Compose-Dateien. Keinen bekommen Konfigurationsbeispiele, Vorlagen, Daten und Dokumentation (für sie gilt die
LICENSE an der Wurzel) sowie alles unter kernel/patches und kernel/regdb: Das sind Änderungen an fremden
Werken, die deren Lizenz behalten.
"""
import os
import subprocess
import sys

COPYRIGHT = "SPDX-FileCopyrightText: 2026 Max Grobecker und Pedalfunk-Mitwirkende"
LICENSE = "SPDX-License-Identifier: Apache-2.0"

SLASH = {".cpp", ".hpp", ".kt", ".kts", ".js"}
HASH = {".py", ".sh", ".yml", ".yaml", ".cmake"}
HASH_NAMES = {"CMakeLists.txt", "Dockerfile"}
BLOCK = {".css"}
MARKUP = {".xml", ".html"}
# Fremde Werke mit eigener Lizenz
FOREIGN = ("kernel/patches/", "kernel/regdb/")
# So weit oben muss der Vermerk stehen, damit er als vorhanden gilt
HEAD_LINES = 12


def comment_style(path, first_line):
    """:return: "slash", "hash", "block", "markup" oder None, wenn die Datei keinen Vermerk bekommt"""
    name = os.path.basename(path)
    extension = os.path.splitext(name)[1]
    if path.startswith(FOREIGN):
        return None
    if extension in SLASH:
        return "slash"
    if extension in HASH or name in HASH_NAMES:
        return "hash"
    if extension in BLOCK:
        return "block"
    if extension in MARKUP:
        return "markup"
    # Skripte ohne Endung
    if extension == "" and first_line.startswith("#!"):
        return "hash"
    return None


def header_lines(style):
    if style == "slash":
        return [f"// {COPYRIGHT}", f"// {LICENSE}"]
    if style == "hash":
        return [f"# {COPYRIGHT}", f"# {LICENSE}"]
    if style == "block":
        return ["/*", f" * {COPYRIGHT}", f" * {LICENSE}", " */"]
    return ["<!--", f"    {COPYRIGHT}", f"    {LICENSE}", "-->"]


def with_header(lines, style):
    """
    Der Vermerk steht ganz oben – außer es gibt eine Zeile, die zwingend die erste sein muss
    (Shebang, XML-Deklaration, Doctype). Dann folgt er direkt darauf.
    """
    first = lines[0] if lines else ""
    keep_first = first.startswith("#!") or first.startswith("<?xml") or first.lower().startswith("<!doctype")
    head = lines[:1] if keep_first else []
    rest = lines[1:] if keep_first else lines
    header = header_lines(style)
    # Leerzeile zum folgenden Text, wenn dort gleich Inhalt steht
    separator = [""] if rest and rest[0].strip() and style in ("slash", "hash", "block") else []
    return head + header + separator + rest


def main(arguments):
    fix = "--fix" in arguments
    root = subprocess.run(["git", "rev-parse", "--show-toplevel"], capture_output=True, text=True, check=True).stdout.strip()
    files = subprocess.run(["git", "ls-files", "-z"], capture_output=True, text=True, check=True, cwd=root).stdout.split("\0")

    missing = []
    for path in sorted(filter(None, files)):
        full_path = os.path.join(root, path)
        try:
            with open(full_path, encoding="utf-8") as source:
                text = source.read()
        except (OSError, UnicodeDecodeError):
            # Gelöscht, aber noch im Index, oder eine Binärdatei
            continue
        lines = text.split("\n")
        style = comment_style(path, lines[0])
        if style is None or any(LICENSE in line for line in lines[:HEAD_LINES]):
            continue
        missing.append(path)
        if fix:
            with open(full_path, "w", encoding="utf-8") as output:
                output.write("\n".join(with_header(lines, style)))

    for path in missing:
        print(("ergänzt: " if fix else "fehlt:   ") + path)
    if not missing:
        print("Alle Quelldateien tragen den Lizenzvermerk.")
    return 0 if fix or not missing else 1


if __name__ == "__main__":
    sys.exit(main(sys.argv[1:]))
