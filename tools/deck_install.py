#!/usr/bin/env python3
"""Sets the port up on a Steam Deck (SteamOS, or another Linux with Steam and Proton).

Run it from the unzipped release folder, in Desktop Mode:   bash deck-install.sh
It does what Setup does on Windows, in this folder:

  1. takes your own copy of NieR (Xbox 360) from a folder or a disc image (.iso) and copies it
     into Nier/ (your original is not changed);
  2. optionally takes your downloadable content from a folder;
  3. builds the game's own code into recomp/build/nier_game.dll from your default.xex: the two
     tools that read and recompile it are Windows programs and are run with Proton; the result
     is compiled with llvm-mingw, which is downloaded (84 MB) and removed again afterwards;
  4. puts Microsoft's shader compiler beside nier.exe (Proton's own cannot build the game's
     shaders) and offers to add the game to your Steam library, ready to start.

Nothing here contains the game or its code: both come from your copy.

  deck_install.py [--game <folder or .iso>] [--dlc <folder>] [--proton <Proton folder>]
                  [--toolchain <unpacked llvm-mingw>] [--keep] [--no-steam] [--yes]
  deck_install.py --add-to-steam        only adds the game to the Steam library, as "NieR Gestalt" with
                                        Proton and the launch options set (Steam closes and starts again)
With --game given nothing is asked (for unattended runs); --yes also skips the Steam question.
The same steps as tools/gamefiles.cpp does on Windows; the compiler options must stay the same
there, here and in tools/compile_ppc.ps1.
"""
import argparse
import concurrent.futures
import glob
import hashlib
import os
import shutil
import struct
import subprocess
import sys
import urllib.request

XEX_SHA1 = "3cfb27954693457fe1e37d51f15788ba90178d3e"   # the default.xex this port is made for (title id 535107E8)
TITLE_ID = 0x535107E8
DLC_FOLDER = os.path.join("dlc", "535107E8", "00000002")
TOOLCHAIN_NAME = "llvm-mingw-20261117-ucrt-ubuntu-22.04-x86_64"
TOOLCHAIN_URL = "https://github.com/mstorsjo/llvm-mingw/releases/download/20261117/" + TOOLCHAIN_NAME + ".tar.xz"
TOOLCHAIN_SHA256 = "e7a15a49a2ea95e9f3d8a9d0cfabe5052a4b10fb4777cc54de5a8c27b64bb701"
COMPILE_FLAGS = ["-c", "-std=c++20", "-O3", "-march=haswell", "-mtune=generic", "-msse4.1", "-ffp-contract=on", "-fno-strict-aliasing",
                 "-fno-exceptions", "-fno-rtti", "-ffunction-sections", "-fms-volatile", "-w"]
SECTOR = 0x800


class Stop(Exception):
    """Something the player has to put right; the message says what."""


def say(text=""):
    print(text, flush=True)


# --- a disc image (XDVDFS, the Xbox 360 game partition) -------------------------------------------
class Iso:
    def __init__(self, path):
        self.file = open(path, "rb")
        self.files = []   # (path with / separators, offset, size)
        for start in (0, 0xFD90000, 0x2080000, 0x18300000):   # a bare partition, then full dumps (XGD2, XGD3, XGD1)
            self.file.seek(start + 32 * SECTOR)
            header = self.file.read(28)
            if header[:20] == b"MICROSOFT*XBOX*MEDIA":
                self.partition = start
                root_sector, root_size = struct.unpack("<II", header[20:28])
                self._directory(root_sector, root_size, "", 0)
                return
        raise Stop("this is not an Xbox 360 disc image (no game partition was found in it)")

    def _directory(self, sector, size, prefix, depth):
        if size == 0:
            return
        if depth > 16 or size > 16 * 1024 * 1024:
            raise Stop("the disc image's file table is damaged")
        self.file.seek(self.partition + sector * SECTOR)
        table = self.file.read(size)
        if len(table) != size:
            raise Stop("the disc image is cut short")
        pending, seen = [0], set()
        while pending:
            at = pending.pop()
            if at + 14 > size or at in seen:
                continue
            seen.add(at)
            left, right, start, length, attributes, name_length = struct.unpack_from("<HHIIBB", table, at)
            if left == 0xFFFF and right == 0xFFFF:
                continue   # unused space in the table
            if at + 14 + name_length > size:
                raise Stop("the disc image's file table is damaged")
            name = table[at + 14:at + 14 + name_length].decode("latin1")
            if left and left != 0xFFFF:
                pending.append(left * 4)
            if right and right != 0xFFFF:
                pending.append(right * 4)
            if not name or name in (".", "..") or any(c in name for c in "\\/:"):
                continue
            if attributes & 0x10:
                self._directory(start, length, prefix + name + "/", depth + 1)
            else:
                self.files.append((prefix + name, self.partition + start * SECTOR, length))

    def find(self, name):
        for entry in self.files:
            if entry[0].lower() == name.lower():
                return entry
        return None

    def read(self, entry, chunk=4 << 20):
        _, offset, size = entry
        self.file.seek(offset)
        left = size
        while left > 0:
            data = self.file.read(min(chunk, left))
            if not data:
                raise Stop("the disc image is cut short (%s)" % entry[0])
            left -= len(data)
            yield data


def find_insensitive(folder, *parts):
    """A path under folder whose parts match whatever their case (a copy made on Windows may be in upper case)."""
    for part in parts:
        try:
            names = os.listdir(folder)
        except OSError:
            return None
        match = [n for n in names if n.lower() == part.lower()]
        if not match:
            return None
        folder = os.path.join(folder, match[0])
    return folder


def game_folder(given):
    """The folder that holds default.xex: the one given, or one folder inside it."""
    if find_insensitive(given, "default.xex"):
        return given
    for name in sorted(os.listdir(given)):
        inside = os.path.join(given, name)
        if os.path.isdir(inside) and find_insensitive(inside, "default.xex"):
            return inside
    return None


def skipped(relative):
    return relative.replace("\\", "/").lower().startswith("$systemupdate")


def check_game(source):
    """Stops unless source is the game this port is made for."""
    sha = hashlib.sha1()
    if os.path.isfile(source):
        iso = Iso(source)
        xex = iso.find("default.xex")
        if not xex or not iso.find("media/layer1.cpk"):
            raise Stop("this disc image is not NieR (default.xex and media/layer1.cpk were not found in it)")
        for data in iso.read(xex):
            sha.update(data)
    elif os.path.isdir(source):
        folder = game_folder(source)
        if not folder:
            raise Stop("default.xex was not found in that folder")
        if not find_insensitive(folder, "media", "layer1.cpk"):
            raise Stop("this folder is not NieR (media/layer1.cpk was not found beside default.xex)")
        with open(find_insensitive(folder, "default.xex"), "rb") as f:
            for data in iter(lambda: f.read(1 << 20), b""):
                sha.update(data)
    else:
        raise Stop("that folder or file does not exist")
    if sha.hexdigest() != XEX_SHA1:
        raise Stop("this is another release of the game: its default.xex is not the one this port is made for "
                   "(NieR, Xbox 360, title ID 535107E8), so its code cannot be built")


class Progress:
    def __init__(self, what, total):
        self.what, self.total, self.done, self.shown = what, max(1, total), 0, -1

    def add(self, amount):
        self.done += amount
        percent = min(100, self.done * 100 // self.total)
        if percent != self.shown:
            self.shown = percent
            print("\r%s: %3d%%" % (self.what, percent), end="", flush=True)

    def end(self):
        print("\r%s: done   " % self.what, flush=True)


def copy_game(source, root):
    """Copies the game into root/Nier, in lower case as the port asks for it (default.xex, media/...)."""
    dest = os.path.join(root, "Nier")
    if os.path.isfile(source):
        iso = Iso(source)
        wanted = [e for e in iso.files if not skipped(e[0])]
        progress = Progress("Copying the game", sum(e[2] for e in wanted))
        for entry in wanted:
            target = os.path.join(dest, *entry[0].split("/"))
            os.makedirs(os.path.dirname(target), exist_ok=True)
            with open(target, "wb") as out:
                for data in iso.read(entry):
                    out.write(data)
                    progress.add(len(data))
        progress.end()
        return
    folder = game_folder(source)
    if os.path.realpath(folder) == os.path.realpath(dest):
        return   # already in place
    files = []
    for base, _, names in os.walk(folder):
        for name in names:
            path = os.path.join(base, name)
            relative = os.path.relpath(path, folder)
            if not skipped(relative):
                files.append((path, relative, os.path.getsize(path)))
    progress = Progress("Copying the game", sum(f[2] for f in files))
    for path, relative, _ in files:
        target = os.path.join(dest, relative)
        os.makedirs(os.path.dirname(target), exist_ok=True)
        with open(path, "rb") as f, open(target, "wb") as out:
            for data in iter(lambda: f.read(4 << 20), b""):
                out.write(data)
                progress.add(len(data))
    progress.end()


# --- downloadable content -----------------------------------------------------------------------
def is_package(path):
    """A content package as a console stores it: STFS, marketplace content, of this title."""
    try:
        with open(path, "rb") as f:
            header = f.read(0x364)
    except OSError:
        return False
    if len(header) < 0x364 or header[:4] not in (b"LIVE", b"PIRS", b"CON "):
        return False
    return struct.unpack(">I", header[0x344:0x348])[0] == 2 and struct.unpack(">I", header[0x360:0x364])[0] == TITLE_ID


def find_dlc(folder):
    """Packages anywhere under the folder, and folders that hold media/DLC*.cpk (already unpacked)."""
    packages, unpacked = [], []
    for base, folders, names in os.walk(folder):
        media = find_insensitive(base, "media")
        if media and os.path.isdir(media) and any(n.lower().startswith("dlc") and n.lower().endswith(".cpk") for n in os.listdir(media)):
            beside_package = base.endswith(".d") and os.path.isfile(base[:-2])   # what the game unpacked itself
            if not beside_package:
                unpacked.append(base)
            folders[:] = []
            continue
        for name in names:
            path = os.path.join(base, name)
            if os.path.getsize(path) >= 0xB000 and is_package(path):
                packages.append(path)
    return packages, unpacked


def copy_dlc(folder, root):
    packages, unpacked = find_dlc(folder)
    if not packages and not unpacked:
        raise Stop("no NieR downloadable content was found in that folder (a content package for title 535107E8, "
                   "or an unpacked one with media/DLC01.cpk)")
    dest = os.path.join(root, DLC_FOLDER)
    jobs = []

    def short(name, limit):
        return "".join(c if 32 <= ord(c) <= 126 else "_" for c in name)[:limit]

    for path in packages:
        jobs.append((path, os.path.join(dest, short(os.path.basename(path), 42))))
    for number, base in enumerate(unpacked, 1):
        name = os.path.basename(base.rstrip("/"))
        if name.endswith(".d"):
            name = name[:-2]
        name = short(name, 40) or "DLC%d" % number
        for inner, _, names in os.walk(base):
            for file_name in names:
                path = os.path.join(inner, file_name)
                jobs.append((path, os.path.join(dest, name + ".d", os.path.relpath(path, base))))
    progress = Progress("Copying the downloadable content", sum(os.path.getsize(j[0]) for j in jobs))
    for path, target in jobs:
        if os.path.realpath(path) == os.path.realpath(target):
            continue
        os.makedirs(os.path.dirname(target), exist_ok=True)
        with open(path, "rb") as f, open(target, "wb") as out:
            for data in iter(lambda: f.read(4 << 20), b""):
                out.write(data)
                progress.add(len(data))
    progress.end()


# --- Proton -----------------------------------------------------------------------------------
def steam_roots():
    home = os.path.expanduser("~")
    found = []
    for path in (".steam/steam", ".steam/root", ".local/share/Steam", ".var/app/com.valvesoftware.Steam/.local/share/Steam"):
        full = os.path.realpath(os.path.join(home, path))
        if os.path.isdir(full) and full not in found:
            found.append(full)
    return found


def find_proton(given):
    """The folder of a Proton build (it holds the 'proton' script): the one given, or the best one installed."""
    if given:
        if os.path.isfile(os.path.join(given, "proton")):
            return given, steam_roots()[0] if steam_roots() else os.path.dirname(given)
        raise Stop("no Proton was found in %s (it should hold a file called proton)" % given)
    candidates = []
    for root in steam_roots():
        libraries = [root]
        try:   # other Steam libraries (an SD card)
            with open(os.path.join(root, "steamapps", "libraryfolders.vdf"), encoding="utf-8", errors="replace") as f:
                for line in f:
                    parts = line.strip().split('"')
                    if len(parts) >= 4 and parts[1] == "path" and os.path.isdir(parts[3]):
                        libraries.append(parts[3])
        except OSError:
            pass
        for library in libraries:
            for path in glob.glob(os.path.join(library, "steamapps", "common", "Proton*")):
                candidates.append((path, root))
        for path in glob.glob(os.path.join(root, "compatibilitytools.d", "*")):
            candidates.append((path, root))
    candidates = [(p, r) for p, r in candidates if os.path.isfile(os.path.join(p, "proton"))]
    if not candidates:
        raise Stop("Proton was not found. In Steam, open Library, tick Tools in the filter, install \"Proton Experimental\", "
                   "and run this again")

    def rank(item):
        name = os.path.basename(item[0]).lower()
        if "experimental" in name:
            return (3, name)
        digits = [int(x) for x in "".join(c if c.isdigit() else " " for c in name).split()[:2]]
        return (2 if name.startswith("proton ") else 1, digits, name)

    return max(candidates, key=rank)


def run_windows(proton, steam_root, prefix, program, arguments, directory, log):
    """Runs a Windows program with Proton; its output goes to the log. The arguments are paths relative to directory."""
    environment = dict(os.environ)
    environment["STEAM_COMPAT_DATA_PATH"] = prefix
    environment["STEAM_COMPAT_CLIENT_INSTALL_PATH"] = steam_root
    environment.setdefault("SteamAppId", "0")
    environment["WINEDEBUG"] = "-all"
    os.makedirs(prefix, exist_ok=True)
    with open(log, "ab") as out:
        out.write(("== %s %s\n" % (program, " ".join(arguments))).encode())
        out.flush()
        return subprocess.run([sys.executable, os.path.join(proton, "proton"), "run", program] + arguments,
                              cwd=directory, env=environment, stdout=out, stderr=subprocess.STDOUT).returncode


# --- the game's code ------------------------------------------------------------------------------
def sha256_of(path):
    digest = hashlib.sha256()
    with open(path, "rb") as f:
        for data in iter(lambda: f.read(1 << 20), b""):
            digest.update(data)
    return digest.hexdigest()


def toolchain(work, given):
    """The folder of an unpacked llvm-mingw: the one given, or one downloaded now."""
    compiler = os.path.join("bin", "x86_64-w64-mingw32-clang++")
    if given:
        if os.path.isfile(os.path.join(given, compiler)):
            return given
        raise Stop("no compiler was found in %s (%s)" % (given, compiler))
    folder = os.path.join(work, "toolchain")
    unpacked = os.path.join(folder, TOOLCHAIN_NAME)
    if os.path.isfile(os.path.join(unpacked, compiler)) and os.path.isfile(os.path.join(folder, "unpacked")):
        return unpacked
    os.makedirs(folder, exist_ok=True)
    archive = os.path.join(folder, "llvm-mingw.tar.xz")
    if not os.path.isfile(archive) or sha256_of(archive) != TOOLCHAIN_SHA256:
        with urllib.request.urlopen(TOOLCHAIN_URL) as response, open(archive, "wb") as out:
            progress = Progress("Downloading the compiler (llvm-mingw, 84 MB)", int(response.headers.get("Content-Length") or 84000000))
            for data in iter(lambda: response.read(1 << 18), b""):
                out.write(data)
                progress.add(len(data))
            progress.end()
        if sha256_of(archive) != TOOLCHAIN_SHA256:
            os.remove(archive)
            raise Stop("the downloaded compiler is not the expected file (its checksum differs); it was deleted")
    say("Unpacking the compiler...")
    if subprocess.run(["tar", "-xJf", archive, "-C", folder]).returncode != 0 or not os.path.isfile(os.path.join(unpacked, compiler)):
        raise Stop("the compiler could not be unpacked")
    open(os.path.join(folder, "unpacked"), "w").close()
    os.remove(archive)
    return unpacked


def build_game(root, proton, steam_root, given_toolchain, keep):
    work = os.path.join(root, "recomp", "gamebuild")
    config = os.path.join(root, "recomp", "config")
    out = os.path.join(root, "recomp", "out")
    objects = os.path.join(work, "obj")
    target = os.path.join(root, "recomp", "build", "nier_game.dll")
    log = os.path.join(work, "build.log")
    for needed in ("jumptables.exe", "XenonRecomp.exe", "gamelink_dll.cpp", os.path.join("include", "ppc_context.h")):
        if not os.path.isfile(os.path.join(work, needed)):
            raise Stop("a part of this package is missing: recomp/gamebuild/" + needed)
    xex = find_insensitive(os.path.join(root, "Nier"), "default.xex")
    if not xex:
        raise Stop("the game is not installed yet (Nier/default.xex)")
    check_game(os.path.join(root, "Nier"))
    # The recompiler's configuration names the game as ../../Nier/default.xex: on a file system that
    # tells upper case from lower, the copy has to be called just that.
    if os.path.basename(xex) != "default.xex":
        os.rename(xex, os.path.join(os.path.dirname(xex), "default.xex"))
    if os.path.exists(log):
        os.remove(log)

    compiler_folder = toolchain(work, given_toolchain)
    prefix = os.path.join(work, "prefix")

    # 1. Jump tables and function bounds, read from default.xex; then the recompiler's configuration
    #    (what tools/make_config.ps1 does for a developer).
    say("Reading the game's code (the first start of Proton takes a minute)...")
    if run_windows(proton, steam_root, prefix, os.path.join("..", "gamebuild", "jumptables.exe"),
                   ["../../Nier/default.xex", "nier_switch_tables.toml", "nier_functions.snippet.toml"], config, log) != 0 \
            or not os.path.isfile(os.path.join(config, "nier_switch_tables.toml")):
        raise Stop("the game's jump tables could not be read (see recomp/gamebuild/build.log)")

    def lines(name):
        with open(os.path.join(config, name), encoding="latin1") as f:
            return f.read().splitlines()

    manual = [line for line in lines("nier_functions.manual.toml") if line.lstrip().startswith("{")]
    with open(os.path.join(config, "nier.toml"), "w", encoding="latin1", newline="\r\n") as toml:
        for line in lines("nier.base.toml"):
            toml.write(line + "\n")
        for line in lines("nier_functions.snippet.toml"):
            toml.write(line + "\n")
            stripped = line.replace(" ", "").replace("\t", "")
            if stripped.startswith("functions=["):
                for entry in manual:
                    toml.write(entry + "\n")
        for line in lines("nier_hooks.toml"):
            toml.write(line + "\n")

    # 2. PowerPC to C++.
    say("Recompiling the game's code...")
    shutil.rmtree(out, ignore_errors=True)
    os.makedirs(out)
    if run_windows(proton, steam_root, prefix, os.path.join("..", "gamebuild", "XenonRecomp.exe"),
                   ["nier.toml", "../gamebuild/include/ppc_context.h"], config, log) != 0 \
            or not os.path.isfile(os.path.join(out, "ppc_func_mapping.cpp")):
        raise Stop("the game's code could not be recompiled (see recomp/gamebuild/build.log)")

    # 3. Compile, several files at a time.
    sources = sorted(glob.glob(os.path.join(out, "*.cpp"))) + [os.path.join(work, "gamelink_dll.cpp")]
    shutil.rmtree(objects, ignore_errors=True)
    os.makedirs(objects)
    compiler = os.path.join(compiler_folder, "bin", "x86_64-w64-mingw32-clang++")
    includes = ["-I", os.path.join(work, "include", "simde"), "-I", os.path.join(work, "include"), "-I", out]
    try:
        memory_gb = os.sysconf("SC_PHYS_PAGES") * os.sysconf("SC_PAGE_SIZE") / (1 << 30)
    except (ValueError, OSError):
        memory_gb = 8
    jobs = max(1, min(os.cpu_count() or 4, int(memory_gb / 2)))
    progress = Progress("Compiling the game's code (%d files, %d at a time)" % (len(sources), jobs), len(sources))

    def compile_one(source):
        target_object = os.path.join(objects, os.path.basename(source) + ".o")
        result = subprocess.run([compiler] + COMPILE_FLAGS + includes + [source, "-o", target_object], capture_output=True)
        return source, target_object, result

    made = []
    with concurrent.futures.ThreadPoolExecutor(jobs) as pool:
        for source, target_object, result in pool.map(compile_one, sources):
            if result.returncode != 0:
                with open(log, "ab") as f:
                    f.write(result.stdout + result.stderr)
                raise Stop("compiling %s failed (see recomp/gamebuild/build.log)" % os.path.basename(source))
            made.append(target_object)
            progress.add(1)
    progress.end()

    # 4. Link.
    say("Linking nier_game.dll...")
    fresh = os.path.join(objects, "nier_game.dll")
    result = subprocess.run([compiler, "-shared", "-static", "-Wl,--gc-sections", "-Wl,--no-insert-timestamp", "-o", fresh] + made, capture_output=True)
    if result.returncode != 0 or not os.path.isfile(fresh):
        with open(log, "ab") as f:
            f.write(result.stdout + result.stderr)
        raise Stop("linking nier_game.dll failed (see recomp/gamebuild/build.log)")
    os.makedirs(os.path.dirname(target), exist_ok=True)
    os.replace(fresh, target)

    # 5. What was made on the way holds the game's code as text and is not needed again.
    if not keep:
        for folder in (out, objects, os.path.join(work, "toolchain"), prefix):
            shutil.rmtree(folder, ignore_errors=True)
        for made_file in ("nier.toml", "nier_switch_tables.toml", "nier_functions.snippet.toml"):
            try:
                os.remove(os.path.join(config, made_file))
            except OSError:
                pass
    say("The game's code is built: recomp/build/nier_game.dll (sha256 %s)" % sha256_of(target))


# --- Steam ----------------------------------------------------------------------------------------
STEAM_NAME = "NieR Gestalt"


class Unexpected(Exception):
    """Steam's files are not as this script knows them: nothing was changed."""


def vdf_parse(data, at=0):
    """Steam's binary key/value format (shortcuts.vdf): a list of [type, key, value] and where it ended.
    Types: 0 a nested list, 1 a string, 2 a 32-bit number; 8 ends a list."""
    items = []
    while True:
        if at >= len(data):
            raise Unexpected("shortcuts.vdf ends early")
        kind = data[at]
        at += 1
        if kind == 8:
            return items, at
        end = data.index(b"\0", at)
        key = data[at:end]
        at = end + 1
        if kind == 0:
            value, at = vdf_parse(data, at)
        elif kind == 1:
            end = data.index(b"\0", at)
            value = data[at:end]
            at = end + 1
        elif kind == 2:
            value = data[at:at + 4]
            at += 4
        else:
            raise Unexpected("shortcuts.vdf holds a value of a kind this script does not know (%d)" % kind)
        items.append([kind, key, value])


def vdf_dump(items):
    out = b""
    for kind, key, value in items:
        out += bytes([kind]) + key + b"\0"
        out += vdf_dump(value) if kind == 0 else value + b"\0" if kind == 1 else value
    return out + b"\x08"


def entry_get(entry, key):
    for item in entry:
        if item[1].lower() == key.lower():
            return item
    return None


def entry_set(entry, key, kind, value):
    item = entry_get(entry, key)
    if item:
        item[0], item[2] = kind, value
    else:
        entry.append([kind, key, value])


def tool_name(proton):
    """What Steam calls this Proton in its settings, or None when that is not known for certain."""
    name = os.path.basename(proton.rstrip("/"))
    manifest = os.path.join(proton, "compatibilitytool.vdf")
    if os.path.isfile(manifest):   # a tool of the player's own (Proton-GE): the first name under "compat_tools"
        with open(manifest, encoding="utf-8", errors="replace") as f:
            words = [w for i, w in enumerate(f.read().split('"')) if i % 2 == 1]
        if "compat_tools" in words and words.index("compat_tools") + 1 < len(words):
            return words[words.index("compat_tools") + 1]
        return None
    if "experimental" in name.lower():
        return "proton_experimental"
    digits = "".join(c if c.isdigit() else " " for c in name).split()
    return "proton_" + digits[0] if name.startswith("Proton ") and digits else None


def write_steam_entry(root, proton, steam_root):
    """Adds the game to the Steam library by writing the entry into Steam's own files. Steam must not be
    running. Returns what was done, for the player. Raises Unexpected, with nothing changed, when the
    files are not as expected.

    The entry is called "NieR Gestalt", starts nier.exe through deck-launch.sh (the launch options) and,
    when Steam's name for the Proton build is known, has that Proton forced: nothing is left to set."""
    import time
    import zlib
    users = [u for u in glob.glob(os.path.join(steam_root, "userdata", "*")) if os.path.basename(u).isdigit() and os.path.basename(u) != "0"]
    if not users:
        raise Unexpected("no Steam account was found under userdata")
    user = max(users, key=lambda u: os.path.getmtime(os.path.join(u, "config")) if os.path.isdir(os.path.join(u, "config")) else 0)
    path = os.path.join(user, "config", "shortcuts.vdf")
    original = b"\0shortcuts\0\x08\x08"
    if os.path.isfile(path):
        with open(path, "rb") as f:
            original = f.read()
    # The whole file is one list holding the "shortcuts" list. Read it and write it back unchanged first:
    # if that does not give the same bytes, the file is not what this script understands.
    tree, end = vdf_parse(original)
    if end != len(original) or len(tree) != 1 or tree[0][0] != 0 or tree[0][1].lower() != b"shortcuts" or vdf_dump(tree) != original:
        raise Unexpected("shortcuts.vdf does not read back as it is")
    entries = tree[0][2]

    executable = os.path.join(root, "recomp", "build", "nier.exe")
    launcher = os.path.join(root, "deck-launch.sh")
    stale = os.path.join(root, STEAM_NAME + ".desktop")   # what an earlier version of this script handed to Steam

    def target(entry):
        item = entry_get(entry[2], b"Exe")
        return item[2].decode("utf-8", "replace").strip('"') if item else ""

    entries[:] = [e for e in entries if target(e) != stale]
    mine = next((e for e in entries if target(e) == executable), None)
    taken = {struct.unpack("<I", entry_get(e[2], b"appid")[2])[0] for e in entries if entry_get(e[2], b"appid")}
    if mine is None:
        appid = zlib.crc32((executable + STEAM_NAME).encode()) | 0x80000000
        while appid in taken:
            appid = (appid + 1) | 0x80000000
        mine = [0, b"", [
            [2, b"appid", struct.pack("<I", appid)], [1, b"appname", b""], [1, b"Exe", b""], [1, b"StartDir", b""], [1, b"icon", b""],
            [1, b"ShortcutPath", b""], [1, b"LaunchOptions", b""], [2, b"IsHidden", struct.pack("<I", 0)],
            [2, b"AllowDesktopConfig", struct.pack("<I", 1)], [2, b"AllowOverlay", struct.pack("<I", 1)], [2, b"OpenVR", struct.pack("<I", 0)],
            [2, b"Devkit", struct.pack("<I", 0)], [1, b"DevkitGameID", b""], [2, b"DevkitOverrideAppID", struct.pack("<I", 0)],
            [2, b"LastPlayTime", struct.pack("<I", 0)], [1, b"FlatpakAppID", b""], [1, b"sortas", b""], [0, b"tags", []]]]
        entries.append(mine)
    appid_item = entry_get(mine[2], b"appid")
    if not appid_item:
        raise Unexpected("the game's entry in shortcuts.vdf has no number")
    appid = struct.unpack("<I", appid_item[2])[0]
    entry_set(mine[2], b"appname", 1, STEAM_NAME.encode())
    entry_set(mine[2], b"Exe", 1, ('"%s"' % executable).encode())
    entry_set(mine[2], b"StartDir", 1, (os.path.dirname(executable) + "/").encode())
    entry_set(mine[2], b"LaunchOptions", 1, ('"%s" %%command%%' % launcher).encode())
    for number, entry in enumerate(entries):
        entry[1] = str(number).encode()
    written = vdf_dump(tree)
    check, check_end = vdf_parse(written)
    if check_end != len(written) or vdf_dump(check) != written:
        raise Unexpected("the new shortcuts.vdf does not read back")

    stamp = time.strftime("%Y%m%d-%H%M%S")
    done = []
    os.makedirs(os.path.dirname(path), exist_ok=True)
    if os.path.isfile(path):
        shutil.copy2(path, path + ".before-nier-" + stamp)
    with open(path + ".new", "wb") as f:
        f.write(written)
    os.replace(path + ".new", path)
    done.append("the library entry \"%s\", with its launch options" % STEAM_NAME)
    try:
        os.remove(stale)
    except OSError:
        pass

    # Forcing Proton for the entry: "CompatToolMapping" in config.vdf (text), a block keyed by the entry's number.
    tool = tool_name(proton)
    config = os.path.join(steam_root, "config", "config.vdf")
    forced = False
    if tool and os.path.isfile(config):
        with open(config, encoding="utf-8", errors="surrogateescape", newline="") as f:
            text = f.read()
        key = text.find('"CompatToolMapping"')
        brace = text.find("{", key) if key >= 0 else -1
        if brace >= 0 and text.count("{") == text.count("}") and text.count('"CompatToolMapping"') == 1:
            line_start = text.rfind("\n", 0, key) + 1
            indent = text[line_start:key]
            newline = "\r\n" if "\r\n" in text else "\n"
            block = (newline + indent + "\t\"%d\"" + newline + indent + "\t{" + newline + indent + "\t\t\"name\"\t\t\"%s\"" + newline +
                     indent + "\t\t\"config\"\t\t\"\"" + newline + indent + "\t\t\"priority\"\t\t\"250\"" + newline + indent + "\t}") % (appid, tool)
            close = brace
            depth = 0
            for i in range(brace, len(text)):   # the block's own closing brace
                if text[i] == "{":
                    depth += 1
                elif text[i] == "}":
                    depth -= 1
                    if depth == 0:
                        close = i
                        break
            inside = text[brace:close]
            if '"%d"' % appid in inside:
                forced = True   # already mapped (an entry made before): left as the player set it
            elif close > brace:
                changed = text[:brace + 1] + block + text[brace + 1:]
                if changed.count("{") == changed.count("}"):
                    shutil.copy2(config, config + ".before-nier-" + stamp)
                    with open(config + ".new", "w", encoding="utf-8", errors="surrogateescape", newline="") as f:
                        f.write(changed)
                    os.replace(config + ".new", config)
                    forced = True
                    done.append("%s forced for it" % os.path.basename(proton.rstrip("/")))
    return done, forced


def steam_is_running():
    return subprocess.run(["pgrep", "-x", "steam"], capture_output=True).returncode == 0


def add_to_steam(root, proton, steam_root):
    """Adds the game to the Steam library. Returns (added, by hand): what is left for the player to set.

    Steam's own way in (steamos-add-to-steam) names the entry after the file, "nier.exe", and leaves
    Proton and the launch options to the player; given a desktop entry it takes the name but then
    starts the desktop file instead of the game (tried 2026-11-29). So the entry is written into
    Steam's files, which Steam only reads when it starts: Steam is closed for it and started again.
    In Gaming Mode Steam is the whole screen and is not closed; and when its files are not as expected,
    nothing is written. Both fall back to Steam's own way."""
    import time
    executable = os.path.join(root, "recomp", "build", "nier.exe")
    gaming_mode = os.environ.get("XDG_CURRENT_DESKTOP", "").lower() == "gamescope" or \
        subprocess.run(["pgrep", "-f", "gamescope-session"], capture_output=True).returncode == 0
    if not gaming_mode:
        was_running = steam_is_running()
        try:
            if was_running:
                say("Closing Steam for a moment...")
                subprocess.run(["steam", "-shutdown"], stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL)
                for _ in range(120):
                    if not steam_is_running():
                        break
                    time.sleep(0.5)
                else:
                    raise Unexpected("Steam did not close")
                time.sleep(2)   # it writes its files on the way out
            done, forced = write_steam_entry(root, proton, steam_root)
            say("Written to Steam: " + "; ".join(done) + ".")
            return True, [] if forced else ["proton"]
        except (Unexpected, OSError, ValueError, struct.error) as problem:
            say("The entry was not written (%s); adding the game Steam's own way instead." % problem)
        finally:
            if was_running:
                say("Starting Steam again...")
                subprocess.Popen(["steam"], stdin=subprocess.DEVNULL, stdout=subprocess.DEVNULL, stderr=subprocess.DEVNULL, start_new_session=True)
                time.sleep(8)
    if shutil.which("steamos-add-to-steam") and subprocess.run(["steamos-add-to-steam", executable]).returncode == 0:
        return True, ["name", "proton", "options"]
    return False, ["add", "proton", "options"]


def steam_steps(root, proton, added, by_hand):
    """Tells the player what is left to do in Steam."""
    executable = os.path.join(root, "recomp", "build", "nier.exe")
    launcher = os.path.join(root, "deck-launch.sh")
    steps = []
    if not added:
        steps.append("In Steam (Desktop Mode): Games > Add a Non-Steam Game to My Library > Browse, show all files, and pick\n       %s" % executable)
    elif "name" in by_hand:
        steps.append("The game is in your Steam library as nier.exe; rename it in its Properties if you like.")
    else:
        steps.append("The game is in your Steam library as \"%s\"." % STEAM_NAME)
    if "proton" in by_hand:
        steps.append("Its Properties > Compatibility: tick \"Force the use of a specific Steam Play compatibility tool\"\n     and choose %s." % os.path.basename(proton.rstrip("/")))
    if "options" in by_hand:
        steps.append("Its Properties > Launch Options:\n       \"%s\" %%command%%" % launcher)
    steps.append("Start it from the library. README.txt has the settings that held 60 fps on a Deck.")
    for number, step in enumerate(steps, 1):
        say("  %d. %s" % (number, step))


# --- asking ---------------------------------------------------------------------------------------
def picker(title, directory):
    """A file or folder chosen in a dialog, or None when there is no desktop to show one on."""
    if not (os.environ.get("DISPLAY") or os.environ.get("WAYLAND_DISPLAY")):
        return None
    if shutil.which("zenity"):
        command = ["zenity", "--file-selection", "--title", title] + (["--directory"] if directory else [])
    elif shutil.which("kdialog"):
        command = ["kdialog", "--title", title, "--getexistingdirectory" if directory else "--getopenfilename", os.path.expanduser("~")]
    else:
        return None
    result = subprocess.run(command, capture_output=True, text=True)
    return result.stdout.strip() or None if result.returncode == 0 else None


def ask(question, choices):
    while True:
        answer = input("%s [%s] " % (question, "/".join(choices))).strip().lower()
        if answer in choices:
            return answer


def main():
    parser = argparse.ArgumentParser(description="Sets the port up on a Steam Deck.")
    parser.add_argument("--game")
    parser.add_argument("--dlc")
    parser.add_argument("--proton")
    parser.add_argument("--toolchain")
    parser.add_argument("--keep", action="store_true", help="keep the compiler and the recompiled sources")
    parser.add_argument("--no-steam", action="store_true")
    parser.add_argument("--add-to-steam", action="store_true", help="only add the game to the Steam library")
    parser.add_argument("--yes", action="store_true", help="ask nothing")
    arguments = parser.parse_args()
    root = os.path.dirname(os.path.abspath(__file__))
    unattended = bool(arguments.game) or arguments.yes
    try:
        if not os.path.isfile(os.path.join(root, "recomp", "build", "nier.exe")):
            raise Stop("run this from the unzipped release folder (recomp/build/nier.exe was not found beside it)")
        if arguments.add_to_steam:
            proton, steam_root = find_proton(arguments.proton)
            added, by_hand = add_to_steam(root, proton, steam_root)
            say()
            steam_steps(root, proton, added, by_hand)
            return 0
        proton, steam_root = find_proton(arguments.proton)
        say("NieR Gestalt Recompiled: setting up in %s" % root)
        say("Proton: %s" % proton)

        installed = find_insensitive(os.path.join(root, "Nier"), "default.xex")
        game = arguments.game
        if not game and not (installed and unattended):
            if installed and ask("The game is already in the Nier folder. Keep it as it is?", ["y", "n"]) == "y":
                game = None
            else:
                say("\nThe game itself is not part of this download. Choose your own copy of NieR (Xbox 360):")
                kind = ask("  an extracted folder (f) or a disc image, .iso (i)?", ["f", "i"])
                game = picker("The folder with default.xex and media" if kind == "f" else "The disc image of NieR", kind == "f") \
                    or input("  Path: ").strip().strip("'\"")
        if game:
            game = os.path.expanduser(game)
            say("Checking %s..." % game)
            check_game(game)
            free = shutil.disk_usage(root).free
            if free < 8 << 30:
                raise Stop("not enough room here: 8 GB are needed and %.1f GB are free" % (free / (1 << 30)))
            copy_game(game, root)
        elif not installed:
            raise Stop("the game is needed: give --game <folder or .iso>")

        dlc = arguments.dlc
        if not dlc and not unattended and ask("\nAdd your downloadable content (\"The World of Recycled Vessel\") from a folder?", ["y", "n"]) == "y":
            dlc = picker("The folder with your NieR downloadable content", True) or input("  Path: ").strip().strip("'\"")
        if dlc:
            copy_dlc(os.path.expanduser(dlc), root)

        say()
        build_game(root, proton, steam_root, arguments.toolchain, arguments.keep)

        # Microsoft's HLSL compiler beside nier.exe: the game takes that copy under Proton (main.cpp).
        shader_compiler = os.path.join(root, "recomp", "build", "proton", "d3dcompiler_47.dll")
        if os.path.isfile(shader_compiler):
            shutil.copy2(shader_compiler, os.path.join(root, "recomp", "build", "d3dcompiler_47.dll"))
        elif not os.path.isfile(os.path.join(root, "recomp", "build", "d3dcompiler_47.dll")):
            say("Note: d3dcompiler_47.dll is not in this package; without it beside nier.exe only videos are drawn.")
        launcher = os.path.join(root, "deck-launch.sh")
        if os.path.isfile(launcher):
            os.chmod(launcher, 0o755)

        added, by_hand = False, ["add", "proton", "options"]
        if not arguments.no_steam:
            if arguments.yes or (not unattended and ask("\nAdd the game to your Steam library now, as \"%s\"? (Steam closes and starts again.)" % STEAM_NAME, ["y", "n"]) == "y"):
                added, by_hand = add_to_steam(root, proton, steam_root)
        say("\nDone. To play:")
        steam_steps(root, proton, added, by_hand)
        return 0
    except Stop as stop:
        say("\nStopped: %s." % stop)
        return 1
    except KeyboardInterrupt:
        say("\nStopped.")
        return 1


if __name__ == "__main__":
    sys.exit(main())
