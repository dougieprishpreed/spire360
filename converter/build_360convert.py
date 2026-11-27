#!/usr/bin/env python3
"""Builds 360convert.exe (converter/convert360.py as one Windows executable).

    python converter/build_360convert.py [--out out/release]

On Windows, with Python 3.10+ and the .NET 10 SDK. It makes a virtual
environment of its own (out/convert360/venv) with the converter's packages
and PyInstaller, publishes tools/fmod_metadata as a self-contained
FmodMetadata.exe, and bundles them with Godot's export scripts and the
release spire360.ini. Godot itself is not bundled: 360convert downloads it
on its first run. No game file goes in.

Output: <out>/360convert.exe and <out>/360convert-licenses.txt (the
licences of what the executable carries; also `360convert.exe --licenses`).
"""
import argparse
import os
import subprocess
import sys

ROOT = os.path.normpath(os.path.join(os.path.dirname(os.path.abspath(__file__)), ".."))
WORK = os.path.join(ROOT, "out", "convert360")
# Pinned: the versions the packs played on the console were converted with
# (Pillow 13's resizing gave 120 of the textures other pixels, 2026-11-26)
PACKAGES = ["numpy==2.5.3", "Pillow==12.3.0", "texture2ddecoder==1.0.6", "etcpak==0.9.15", "zstandard==0.25.0",
            "soundfile==0.14.0", "archspec==0.2.6", "pyinstaller==6.22.3"]
# the .NET pieces FmodMetadata.exe carries (tools/fmod_metadata, its packages)
DOTNET_NOTICES = """\
==== FmodMetadata.exe (tools/fmod_metadata, published self-contained) ====
.NET runtime: MIT License, Copyright (c) .NET Foundation and Contributors.
  https://github.com/dotnet/runtime (LICENSE.TXT, THIRD-PARTY-NOTICES.TXT)
FModBankParser 1.2.0: Apache License 2.0. https://github.com/Masusder/FModBankParser
Fmod5Sharp 3.0.1: MIT License. https://github.com/SamboyCoding/Fmod5Sharp
NAudio.Core: MIT License. https://github.com/naudio/NAudio
NVorbis: MIT License. https://github.com/NVorbis/NVorbis
OggVorbisEncoder: MIT License. https://github.com/SteveLillis/.NET-Ogg-Vorbis-Encoder

==== libsndfile (in the soundfile package) ====
libsndfile is LGPL-2.1 (and the MP3 decoder it carries, mpg123, LGPL-2.1):
https://github.com/libsndfile/libsndfile, https://www.mpg123.de. It is a
separate library (libsndfile_x64.dll) the executable loads at run time;
this script and converter/convert360.py rebuild the executable with
another build of it.

==== Godot 4.5.1 ====
Not bundled: downloaded on the first run from the official release
(https://github.com/godotengine/godot, MIT License).
"""


def run(cmd, **kw):
    print("+", " ".join(cmd), flush=True)
    subprocess.run(cmd, check=True, **kw)


def licenses(python, out_path):
    """Every bundled distribution's licence files, then the .NET ones."""
    script = r"""
import importlib.metadata as md, sys
skip = {"pip", "setuptools", "pyinstaller", "pyinstaller-hooks-contrib", "altgraph", "pefile",
        "pywin32-ctypes", "packaging", "wheel"}
seen = set()
out = []
for d in sorted(md.distributions(), key=lambda d: d.metadata["Name"].lower()):
    name = d.metadata["Name"]
    if name.lower() in skip or name.lower() in seen:
        continue
    seen.add(name.lower())
    files = [f for f in (d.files or []) if any(k in str(f).lower() for k in ("license", "copying", "notice"))
             and not str(f).endswith((".py", ".pyc"))]
    out.append("==== %s %s (%s) ====" % (name, d.version, d.metadata.get("License-Expression")
                                         or (d.metadata.get("License") or "").split("\n")[0]))
    for f in files:
        try:
            out.append("---- " + str(f) + "\n" + f.locate().read_text(encoding="utf-8", errors="replace").strip())
        except OSError:
            pass
    out.append("")
import os
base = sys.base_prefix
for n in ("LICENSE.txt", "LICENSE"):
    p = os.path.join(base, n)
    if os.path.isfile(p):
        out.append("==== Python %s ====" % sys.version.split()[0])
        out.append(open(p, encoding="utf-8", errors="replace").read().strip())
        break
sys.stdout.reconfigure(encoding="utf-8")
print("\n".join(out))
"""
    text = subprocess.run([python, "-c", script], check=True, capture_output=True, text=True,
                          encoding="utf-8").stdout
    with open(out_path, "w", encoding="utf-8", newline="\r\n") as f:
        f.write("360convert.exe carries the following, under their licences.\n\n")
        f.write(DOTNET_NOTICES + "\n")
        f.write(text)


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("--out", default=os.path.join(ROOT, "out", "release"))
    a = ap.parse_args()
    if sys.platform != "win32":
        sys.exit("360convert.exe is built on Windows")
    os.makedirs(WORK, exist_ok=True)
    os.makedirs(a.out, exist_ok=True)
    venv = os.path.join(WORK, "venv")
    python = os.path.join(venv, "Scripts", "python.exe")
    if not os.path.isfile(python):
        run([sys.executable, "-m", "venv", venv])
    run([python, "-m", "pip", "install", "-q", "--upgrade", "pip"])
    run([python, "-m", "pip", "install", "-q"] + PACKAGES)

    fmod = os.path.join(ROOT, "out", "tools", "fmod_metadata_exe")
    run(["dotnet", "publish", os.path.join(ROOT, "tools", "fmod_metadata", "FmodMetadata.csproj"), "-c", "Release",
         "-r", "win-x64", "--self-contained", "true", "-p:PublishSingleFile=true",
         "-p:EnableCompressionInSingleFile=true", "-p:IncludeNativeLibrariesForSelfExtract=true", "-p:DebugType=none",
         "-o", fmod, "--nologo"])

    notices = os.path.join(a.out, "360convert-licenses.txt")
    licenses(python, notices)
    sep = os.pathsep
    data = [(os.path.join(ROOT, "tools", "godot", n), "tools/godot") for n in ("font_export.gd", "procedural_export.gd")]
    data += [(os.path.join(ROOT, "tools", "fmod_metadata", n), "tools/fmod_metadata")
             for n in ("Program.cs", "FmodMetadata.csproj")]
    data += [(os.path.join(ROOT, "tools", "install", "spire360.ini"), "tools/install"), (notices, ".")]
    cmd = [python, "-m", "PyInstaller", "--noconfirm", "--clean", "--onefile", "--console", "--name", "360convert",
           "--distpath", a.out, "--workpath", os.path.join(WORK, "build"), "--specpath", WORK,
           "--paths", os.path.join(ROOT, "converter"), "--hidden-import", "convert",
           "--collect-binaries", "soundfile", "--collect-data", "soundfile",
           # etcpak picks its SIMD build from archspec's CPU tables
           "--collect-data", "archspec",
           "--add-binary", os.path.join(fmod, "FmodMetadata.exe") + sep + ".",
           "--exclude-module", "tkinter"]
    for src, dst in data:
        cmd += ["--add-data", src + sep + dst]
    run(cmd + [os.path.join(ROOT, "converter", "convert360.py")])
    exe = os.path.join(a.out, "360convert.exe")
    print(f"Built {exe} ({os.path.getsize(exe) / 1048576:.1f} MB) and {notices}")


if __name__ == "__main__":
    main()
