#!/bin/sh
# SPDX-License-Identifier: MIT
#
# Makes the release ZIP of a plug-in for the unit (SPEC 2, Files and folders):
#
#   ./package.sh <unit .clap> <docs folder> <out.zip>
#
# The ZIP unzips at the root of the stick and holds exactly
#   Plugins/<name>.clap        the plug-in, built with cmake/sixteen-unit.cmake
#   Plugins/<name>-docs/...    every file of <docs folder>: readme, licences, data
# and nothing else. It refuses a .clap that is not a 32-bit ARM ELF file (a desktop build) and a docs folder with a
# .clap in it. Needs python3 for the ZIP (its zipfile module), which writes the same ZIP for the same files.
set -eu

if [ $# -ne 3 ]; then
  echo "usage: $0 <unit .clap> <docs folder> <out.zip>" >&2
  exit 2
fi
clap=$1
docs=$2
out=$3

case "$clap" in
  *.clap) ;;
  *) echo "not a .clap file: $clap" >&2; exit 1 ;;
esac
if [ ! -f "$clap" ]; then
  echo "no such file: $clap (a macOS bundle is a desktop build)" >&2
  exit 1
fi
if [ ! -d "$docs" ]; then
  echo "no such folder: $docs" >&2
  exit 1
fi

# The ELF header: magic 7f 45 4c 46, class 1 (32-bit), data 1 (little-endian), machine 40 (ARM) at byte 18.
header=$(od -An -tx1 -N20 "$clap" | tr -d ' \n')
case "$header" in
  7f454c460101*) ;;
  *) echo "$clap is not a 32-bit ELF file: build it with cmake/sixteen-unit.cmake" >&2; exit 1 ;;
esac
if [ "$(printf '%s' "$header" | cut -c37-40)" != "2800" ]; then
  echo "$clap is not an ARM binary: build it with cmake/sixteen-unit.cmake" >&2
  exit 1
fi

name=$(basename "$clap" .clap)
python3 - "$clap" "$docs" "$out" "$name" <<'PY'
import os
import sys
import zipfile

clap, docs, out, name = sys.argv[1:]
entries = [(clap, "Plugins/%s.clap" % name)]
for root, dirs, files in os.walk(docs):
    dirs[:] = sorted(d for d in dirs if not d.startswith("."))
    for f in sorted(files):
        if f.startswith("."):  # .DS_Store and other hidden files stay out
            continue
        if f.endswith(".clap"):
            sys.exit("the docs folder holds a .clap (%s): a release ZIP has exactly one" % f)
        path = os.path.join(root, f)
        rel = os.path.relpath(path, docs).replace(os.sep, "/")
        entries.append((path, "Plugins/%s-docs/%s" % (name, rel)))

with zipfile.ZipFile(out, "w") as z:
    for path, arc in entries:
        info = zipfile.ZipInfo(arc, date_time=(1980, 1, 1, 0, 0, 0))  # a fixed date: the same files, the same ZIP
        info.compress_type = zipfile.ZIP_DEFLATED
        info.external_attr = 0o644 << 16
        with open(path, "rb") as fh:
            z.writestr(info, fh.read())
print("wrote %s:" % out)
for _, arc in entries:
    print("  " + arc)
PY
