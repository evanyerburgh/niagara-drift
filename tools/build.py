#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-3.0-only
# Copyright (C) 2026 Leo Kuroshita (@kurogedelic), Hügelton Instruments
"""Build OMNI (built on Felucca, as X0X is): the app, the update loader and an installable .fwsc package.

  tools/build.py [--release X.Y[-suffix]]

Outputs in build/: omni.bin (app), loader/ota.bin (update loader, Felucca's, unchanged),
omni.fwsc (package). See BUILDING.md for the toolchain and the SDK.

The app is built with the open pi32v2 LLVM (tools/get_open_toolchain.sh), run natively; OM_TOOLCHAIN=jieli builds it with
JieLi's compiler, to compare. The update loader is always built with JieLi's toolchain, which is Linux x86-64 only:
JIELI_TOOLCHAIN points at it; on macOS (or with JIELI_DOCKER=1) each of its tools runs in a linux/amd64 container.
"""
import argparse
import hashlib
import json
import os
import platform
import re
import struct
import subprocess
import sys
from concurrent.futures import ThreadPoolExecutor
from pathlib import Path

SRC = Path(__file__).resolve().parents[1]
FW = SRC / "firmware"
OUT = SRC / "build"
GEN = OUT / "gen"
LDR = OUT / "loader"
sys.path.insert(0, str(SRC / "tools"))
import fm1pkg_make  # noqa: E402
import lz4blk  # noqa: E402

APP_XIP = 0x02000120                # app.bin offset 0 in the XIP map; the SPL jumps here
APP_SLOT = fm1pkg_make.APP_SLOT
LOADER_LOAD = 0x01C0A800
LOADER_NAME = b"usb_hid_ota.bin"    # the file name the SPL looks for
DOCKER_IMAGE = os.environ.get("JIELI_DOCKER_IMAGE", "debian:bookworm-slim")
CFLAGS = ["-Os", "-ffunction-sections", "-fno-builtin", "-Wall", "-Wno-unused-function"]
# the AC79's single-precision FPU (the SDK's own flags); no fused multiply-add, so the host
# build (-ffp-contract=off) computes the same samples
FPU = ["-mcpu=r3", "-mfprev1", "-ffp-contract=off"]
# the instrument: a separate unit at -O2
O2_UNITS = ["dsp/drone.c"]
IR_FILES = []                       # (build_app: the units' IR, for the stack check)
LINE = re.compile(r"^\s*([0-9a-f]+):\s+((?:[0-9a-f]{2} )+)\s*\t(.*)$")

# SDK files of AC79NN_SDK_V1.2.1_2023-12-13 (the tested version)
SDK_SHA256 = {
    "uboot.boot": "4e3b4c220dc96641cb5a723f41e68ce41d5261ae9434bb33fbd7f2c59976ded4",
    "cfg_tool.bin": "276579954f076886a6a7694f65dc71c034a63a2c204b76749065c0ac7b010d1b",
    "cfg/eq_cfg_hw.bin": "41167491bffed4651750719c973d2758adeb9021a5670d02d6a53c85ed80ea7d",
}

PRODUCT = "FM-1_800"                # package identity; release builds are FM-1_8XXYYZZ (see main)
VERSION = None                      # FELUCCA_VERSION for release builds (default: firmware/src/ui.c)


def toolchain():
    tc = os.environ.get("JIELI_TOOLCHAIN")
    if not tc or not (Path(tc) / "pi32v2" / "bin" / "clang").exists():
        raise SystemExit("JIELI_TOOLCHAIN must point at the JieLi Linux toolchain "
                         "(the directory with pi32v2/ and common/; see tools/get_toolchain.sh)")
    return Path(tc).resolve()


# The app's compiler: the open pi32v2 LLVM (github.com/jvitkauskas/pi32v2-llvm), the release tools/get_open_toolchain.sh
# names, run natively; OM_OPEN_TC: another one's bin/, to try it. OM_TOOLCHAIN=jieli: JieLi's, to compare. The same samples
# from both (2026-12-23, in fm1-emu), for less CPU and flash. The update loader stays with JieLi's: it rewrites the flash,
# and it's proven. After fm1-base's build.py (Charles Vestal, MPL-2.0; LICENSING.md).
TOOLCHAIN = os.environ.get("OM_TOOLCHAIN", "open")
OPEN = TOOLCHAIN == "open"
OPEN_VERSION = re.search(r"^VERSION=(\S+)$", (SRC / "tools" / "get_open_toolchain.sh").read_text(), re.M).group(1)
OPEN_CFLAGS = "-mllvm -unroll-threshold=100"     # its own unrolling overflows the RAM code (.ram_text) by 180 B


def open_tc():
    plat = {"Darwin": "macos", "Linux": "linux"}.get(platform.system(), platform.system())
    arch = "arm64" if platform.machine() in ("arm64", "aarch64") else "x64"
    d = Path(os.environ.get("OM_OPEN_TC") or
             Path.home() / ".pi32v2-llvm" / f"pi32v2-llvm-{OPEN_VERSION}-{plat}-{arch}" / "bin").expanduser()
    if not (d / "clang").exists() or not (d / "ld.lld").exists():
        raise SystemExit(f"build: no compiler at {d} (run tools/get_open_toolchain.sh)")
    return d.resolve()


def open_dis(text, syms):
    """llvm-objdump -d's text as JieLi's objdump prints it, for the checks that read it (check,
    stack_depth.py): a function's label "name:" alone on its line (llvm-objdump:
    "02000120 <name>:"), the address without leading zeros, and the annotations JieLi's gives:
      - a branch "call N <name+0x4 : 2000124 >" (llvm-objdump: "<name+0x4>"; the target is the instruction's address +
        its length + N, as JieLi's: checked against every branch to a symbol of one name in LOOM-8, 23,078 of them);
      - a constant loaded by a long form (4 or 6 bytes) "r1 = 29392640 <name+0x2418 : 1c07f00 >": the nearest symbol at
        or below it (llvm-objdump gives none; romref.py reads a load by its "<").
    The compiler's local labels inside a function (.LBB*: a jump table's targets, .Ljta*: the table, ".L0 ": an if
    block's) are no function's start: their label lines go, and a branch to one is named by the function it is in (as
    JieLi's text: "<fn+0x5e8 : ...>"); a table's words then read as stack_depth.py reads them (word_table_end)"""
    import bisect
    tab = sorted({(int(m[1], 16), m[2]) for m in re.finditer(r"^([0-9a-f]+) [^\n]*?\t[0-9a-f]+ ([^\s]+)$", syms, re.M)
                  if not m[2].startswith(".L")})
    at = [a for a, _ in tab]
    fns = sorted((int(m[1], 16), int(m[2], 16)) for m in re.finditer(r"^([0-9a-f]+) .{6}F \S+\t([0-9a-f]+) ", syms, re.M))
    fn_at = [a for a, _ in fns]

    def inside(a):                               # (strictly inside a function: not its start)
        i = bisect.bisect_right(fn_at, a) - 1
        return i >= 0 and fns[i][0] < a < fns[i][0] + fns[i][1]

    def near(v):
        i = bisect.bisect_right(at, v) - 1
        if i < 0:
            return f"0 : {v:x}"
        return f"{tab[i][1]}+{v - tab[i][0]:#X} : {v:x}".replace("0X", "0x").replace("+0x0 :", " :")
    out = []
    label = re.compile(r"^([0-9a-f]+) <([^>]+)>:$")
    line = re.compile(r"^\s*([0-9a-f]+):\s((?:[0-9a-f]{2} )+)\s*\t+(.*)$")
    branch = re.compile(r"\b(?:call|goto) (-?\d+) <([^<>]+)>$")
    load = re.compile(r"^(\w+) = (-?\d+)$")
    for ln in text.splitlines():
        m = label.match(ln)
        if m:
            if not (m[2].startswith(".L") and inside(int(m[1], 16))):
                out += ["", f"{m[2]}:"]
            continue
        m = line.match(ln)
        if not m:
            out.append(ln)
            continue
        addr, raw, ins = int(m[1], 16), m[2], m[3]
        size = len(raw.split())
        b, ld = branch.search(ins), load.match(ins)
        if b:
            to = (addr + size + int(b[1])) & 0xFFFFFFFF
            ins = ins[:b.start(2) - 1] + f"<{near(to)} >"
        elif ld and size >= 4:
            ins += f" <{near(int(ld[2]) & 0xFFFFFFFF)} >"
        out.append(f" {addr:x}:    {raw:<18}\t{ins}")
    return "\n".join(out) + "\n"


def open_cflags():
    return os.environ.get("OM_OPEN_CFLAGS", OPEN_CFLAGS)


def open_tool(tool, rel):
    """JieLi's tool and arguments -> the open toolchain's command"""
    b = open_tc()
    name = tool.rsplit("/", 1)[-1]
    if tool in ("cc", "cxx"):       # (-mfprev1: JieLi's name for the FPU's revision, which the open one's r3 is)
        return [str(b / ("clang" if tool == "cc" else "clang++")), "-target", "pi32v2",
                *[a for a in rel if a != "-mfprev1" and not (a == "-c" and "-S" in rel)], *open_cflags().split()]
    if name == "ld":
        return [str(b / "ld.lld"), *rel]
    if name == "objcopy":
        return [str(b / "llvm-objcopy"), *rel]
    if name == "objdump":
        return [str(b / "llvm-objdump"), *[("--" + a[1:]) if a.startswith("-mcpu=") else a for a in rel]]
    raise SystemExit(f"build: the open toolchain has no stand-in for JieLi's {tool}")


def use_docker():
    native = platform.system() == "Linux" and platform.machine() in ("x86_64", "AMD64")
    return os.environ.get("JIELI_DOCKER", "0" if native else "1") == "1"


_BUILDER = None
_BUILDER_LOCK = __import__("threading").Lock()


def builder():
    """one long-lived toolchain container per source tree (starting a container per tool call cost
    most of the build); it stops by itself after an hour without a build"""
    global _BUILDER
    with _BUILDER_LOCK:            # the loader and the app build in parallel: start it once
        return _builder_start()


def _builder_start():
    global _BUILDER
    if _BUILDER:
        return _BUILDER
    name = "jieli-" + hashlib.sha1(str(SRC).encode()).hexdigest()[:10]
    st = subprocess.run(["docker", "inspect", "-f", "{{.State.Running}}", name], capture_output=True, text=True)
    if st.stdout.strip() != "true":
        subprocess.run(["docker", "rm", "-f", name], capture_output=True)
        r = subprocess.run(["docker", "run", "-d", "--rm", "--name", name, "--platform", "linux/amd64",
                            "-v", f"{SRC}:/work", "-v", f"{toolchain()}:/opt/jieli:ro", "-w", "/work",
                            DOCKER_IMAGE, "sh", "-c", "sleep 3600"], capture_output=True, text=True)
        if r.returncode:
            sys.stderr.write(r.stderr)
            raise SystemExit("build: cannot start the toolchain container")
    else:                           # an hour from now again
        subprocess.run(["docker", "exec", "-d", name, "sh", "-c", "sleep 3600 && kill 1"], capture_output=True)
    _BUILDER = name
    return name


def tc(tool, *args, app=False):
    """run a toolchain binary (pi32v2/bin/..., common/bin/...) with cwd SRC; paths relative to SRC"""
    rel = [str(Path(a).resolve().relative_to(SRC)) if isinstance(a, Path) else a for a in args]
    if app and OPEN:
        return run_tool(tool, open_tool(tool, rel))
    if tool == "cc":                # the toolchain's cc wrapper needs python3; call clang directly
        tool, rel = "pi32v2/bin/clang", ["-target", "pi32v2", *rel]
    elif tool == "cxx":             # C++ (the engines: Mutable Instruments' code)
        tool, rel = "pi32v2/bin/clang++", ["-target", "pi32v2", *rel]
    if use_docker():
        cmd = ["docker", "exec", "-w", "/work", builder(), f"/opt/jieli/{tool}", *rel]
    else:
        cmd = [str(toolchain() / tool), *rel]
    return run_tool(tool, cmd)


def run_tool(tool, cmd):
    r = subprocess.run(cmd, cwd=SRC, capture_output=True, text=True)
    if r.returncode:
        sys.stderr.write(r.stdout + r.stderr)
        raise SystemExit(f"build: {tool} failed")
    if r.stderr.strip():
        sys.stderr.write(r.stderr)
    return r.stdout


def tc_all(*cmds, app=False):
    # at most 4 at once: a podman machine drops concurrent container connections (ssh EOF)
    with ThreadPoolExecutor(min(len(cmds), int(os.environ.get("OM_JOBS", "4")))) as ex:
        return list(ex.map(lambda c: tc(*c, app=app), cmds))


def tools_py(name):
    return str(SRC / "tools" / name)


def generate():
    """generated headers: the font (Felucca's); the screen reader's words link (fm1-reader's gen_words.py)"""
    GEN.mkdir(parents=True, exist_ok=True)
    for cmd in [[tools_py("gen_font.py"), str(GEN / "felucca_font.h")],
                [tools_py("gen_words.py"), str(SRC / "firmware" / "words.tsv"), str(SRC / "web" / "words"),
                 str(GEN / "ann_words.h")]]:
        r = subprocess.run([sys.executable, *cmd], capture_output=True, text=True)
        sys.stdout.write(r.stdout)
        if r.returncode:
            sys.stderr.write(r.stderr)
            raise SystemExit(f"build: {Path(cmd[0]).name} failed")


# ---- update loader

def crc16(d, c=0):
    for b in d:
        c ^= b << 8
        for _ in range(8):
            c = ((c << 1) ^ 0x1021) if c & 0x8000 else c << 1
        c &= 0xFFFF
    return c


def ldr_head(dcrc, a, b, attr, name):
    body = struct.pack("<HIIBBH16s", dcrc, a, b, attr, 0, 0, name)
    return struct.pack("<H", crc16(body)) + body


def ldr_wrap(image):
    """ota.bin = outer JLFS head (32 B) + inner head (32 B, load address) +
    blocks [clen u32][dlen u32][LZ4 block], dlen 4096 except the last"""
    blocks = bytearray()
    for i in range(0, len(image), 4096):
        raw = image[i:i + 4096]
        c = lz4blk.compress(raw)
        if len(c) > 4096 or lz4blk.decompress(c) != raw:
            raise SystemExit(f"loader: block {i // 4096} does not compress below 4096 B")
        blocks += struct.pack("<II", len(c), len(raw)) + c
    inner = ldr_head(crc16(image), len(image), LOADER_LOAD, 0, LOADER_NAME)
    body = inner + bytes(blocks)
    return ldr_head(crc16(body), 0x20, len(body), 0x41, LOADER_NAME) + body


def build_loader():
    LDR.mkdir(parents=True, exist_ok=True)
    src = FW / "loader"
    flags = [*CFLAGS, "-Ifirmware/hal", "-Ifirmware/src"]
    tc_all(("cc", "-c", src / "crt0_ldr.S", "-o", LDR / "crt0_ldr.o"),
           ("cc", *flags, "-c", src / "loader.c", "-o", LDR / "loader.o"))
    elf = LDR / "loader.elf"
    tc("pi32v2/bin/ld", "--gc-sections", "-e", "_start", "-T", src / "loader.ld",
       LDR / "crt0_ldr.o", LDR / "loader.o", "-o", elf)
    _, dis, hdr, syms = tc_all(("common/bin/objcopy", "-O", "binary", "-j", ".text", elf, LDR / "loader.bin"),
                               ("common/bin/objdump", "-d", elf),
                               ("common/bin/objdump", "-h", elf),
                               ("common/bin/objdump", "-t", elf))
    (LDR / "loader.dis").write_text(dis)
    for ln in hdr.splitlines():     # the loader rewrites the flash: nothing may run from XIP
        p = ln.split()
        if len(p) > 4 and p[1].startswith(".") and int(p[3], 16) >= 0x02000000 and int(p[2], 16):
            raise SystemExit(f"loader: section {p[1]} at {p[3]} is outside RAM")
    image = (LDR / "loader.bin").read_bytes()
    if not image or len(image) > 0x14000:
        raise SystemExit("loader: image empty or too big")
    ota = ldr_wrap(image)
    (LDR / "ota.bin").write_bytes(ota)
    bss = [int(ln.split()[0], 16) for ln in syms.splitlines() if ln.rstrip().endswith("_bss_end")]
    print(f"loader: image {len(image)} B at {LOADER_LOAD:#x}" + (f", bss end {bss[0]:#x}" if bss else ""))
    print(f"loader: ota.bin {len(ota)} B")
    return ota


# ---- app

# The engines' code that runs from RAM (IN_RAM, flattened: every helper inlined; .app_ram), checked there by name: the
# second core's heaviest path (both drones on the String machine with Particle noise), ~4.6 KB
PL_RAM = ["pl_eng_render", "_ZN6plaits19StringMachineEngine6RenderERKNS_16EngineParametersEPfS4_mPb",
          "_ZN12_GLOBAL__N_110PlParticle6RenderERKN6plaits16EngineParametersEPfS5_mPb"]
RT_LEN = int(re.search(r"RAMTEXT \(rwx\): ORIGIN = 0x01C00000, LENGTH = (0x[0-9A-Fa-f]+)",
                       (FW / "app.ld").read_text()).group(1), 16)   # the RAM code region (app.ld's RAMTEXT)


def source_id(flags):
    """the second core's build ID (main_fm1.c c2_start): a hash of the sources and the switches, so the same tree builds
    the same bytes (a release compares byte for byte with GitHub's) and any change to the code gives a new ID (the crash
    bar's only need)"""
    h = hashlib.sha256(" ".join(map(str, [*flags, *([OPEN_VERSION, open_cflags()] if OPEN else [])])).encode())
    for f in sorted(fw_files()) + sorted(p for p in GEN.rglob("*") if p.is_file()):
        h.update(str(f.relative_to(SRC)).encode() + b"\0" + f.read_bytes())
    return h.hexdigest()[:8]


def fw_files():
    """firmware/'s files as GitHub's checkout has them: the ones git tracks, as they are on disk (ledger 199: a stray
    file in firmware/, a .DS_Store or an editor's backup, gave a local build another ID than the same commit's on
    GitHub); every file when the tree isn't a git checkout (a source tarball)"""
    r = subprocess.run(["git", "-C", str(SRC), "ls-files", "-z", "--", str(FW.relative_to(SRC))],
                       capture_output=True)
    if r.returncode != 0:
        return [p for p in FW.rglob("*") if p.is_file()]
    return [SRC / n for n in r.stdout.decode().split("\0") if n and (SRC / n).is_file()]


def build_app():
    flags = [*CFLAGS, *FPU, "-Ifirmware/hal", "-Ifirmware/src", "-Ibuild/gen"]
    for flag in ("OM_CDC", "OM_CLOCK_TEST", "OM_RAM_CODE", "OM_CPU2", "OM_RAILS", "OM_PLAITS", "OM_PL_EARLY", "OM_AUDIO_AHEAD", "OM_PRESSURE_MIDI"):
        v = os.environ.get(flag)    # unset: the default in firmware/src/main.c
        if flag == "OM_RAM_CODE" and v is None:
            v = "1"                 # the audio's hot loops run from RAM (drone.c); OM_RAM_CODE=0: from the flash, to compare
        if flag == "OM_PLAITS" and v is None:
            v = "1"                 # the drones' Plaits engines (drone_plaits.c); OM_PLAITS=0: X-Wave alone, to compare
        if v in ("0", "1"):
            flags.append(f"-D{flag}={v}")
    hz = os.environ.get("OM_INPUT_HZ")   # the panel scan's rate (fm1_input.h FM1_INPUT_HZ): 5000 (unset) or 10000
    if hz in ("10000", "5000"):
        flags.append(f"-DFM1_INPUT_HZ={hz}u")
    flags.append(f'-DFELUCCA_ID="{PRODUCT}"')
    if VERSION:
        flags.append(f'-DOM_VERSION="{VERSION}"')
    flags.append(f"-DOM_BUILD_ID=0x{source_id(flags)}u")
    c1 = []                         # the second core's job stack (fm1_cpu1.h, fm1_cpu1.S): the drones' engines go
    if os.environ.get("OM_PLAITS", "1") == "1":   # deeper than the strings' 480 B (1,040 faulted past the 1,280's guard)
        c1 = ["-DFM1_CPU1_USTACK_BYTES=2304"]
        flags += c1
    o2 = [f if f != "-Os" else "-O2" for f in flags]
    units = [("cc", "-c", FW / "crt0.S", "-o", OUT / "crt0.o"),
             ("cc", "-c", FW / "hal" / "fm1_vec.S", "-o", OUT / "fm1_vec.o"),
             ("cc", "-c", FW / "hal" / "fm1_isr.S", "-o", OUT / "fm1_isr.o"),
             ("cc", *c1, "-c", FW / "hal" / "fm1_cpu1.S", "-o", OUT / "fm1_cpu1.o"),
             ("cc", *flags, "-c", FW / "src" / "main.c", "-o", OUT / "main.o")]
    objs = [OUT / "crt0.o", OUT / "fm1_vec.o", OUT / "fm1_isr.o", OUT / "fm1_cpu1.o", OUT / "main.o"]
    (OUT / "o2").mkdir(parents=True, exist_ok=True)
    for u in O2_UNITS:
        o = OUT / "o2" / (u.replace("/", "_")[:-2] + ".o")
        units.append(("cc", *o2, "-c", FW / "src" / u, "-o", o))
        objs.append(o)
    if os.environ.get("OM_PLAITS", "1") == "1":   # the engines: Mutable Instruments' C++ (firmware/third_party/mutable)
        mi = FW / "third_party" / "mutable"
        cxx = [*o2, "-fdata-sections", "-std=c++11", "-fno-exceptions", "-fno-rtti", "-fno-threadsafe-statics",
               "-DTEST", "-DPLAITS_NO_AUX", "-DPLAITS_TUNED", "-Ifirmware/third_party/compat", "-Ifirmware/third_party/mutable", "-Ifirmware/src/dsp"]
        (OUT / "pl").mkdir(parents=True, exist_ok=True)
        for f in [FW / "src" / "dsp" / "drone_plaits.cc", mi / "plaits/dsp/engine/additive_engine.cc",
                  mi / "plaits/dsp/engine2/string_machine_engine.cc", mi / "plaits/dsp/chords/chord_bank.cc",
                  mi / "plaits/dsp/engine/virtual_analog_engine.cc", mi / "plaits/dsp/engine/swarm_engine.cc",
                  mi / "plaits/dsp/engine/wavetable_engine.cc", mi / "plaits/dsp/engine/grain_engine.cc", mi / "plaits/dsp/engine/noise_engine.cc",
                  mi / "plaits/resources.cc", mi / "stmlib/dsp/units.cc", mi / "stmlib/utils/random.cc"]:
            o = OUT / "pl" / (f.stem + ".o")
            units.append(("cxx", *cxx, "-c", f, "-o", o))
            objs.append(o)
    IR_FILES.clear()                # each C / C++ unit's optimised IR (the backend's input) beside its object: the stack
    for u in list(units):           # check follows the indirect calls on it (tools/stack_ir.py, fm1-base's)
        src = next((a for a in u if isinstance(a, Path) and a.suffix in (".c", ".cc")), None)
        if src is not None:
            ir = Path(str(u[-1])).with_suffix(".opt.ll")
            units.append((u[0], "-S", "-emit-llvm", *u[1:-1], ir))
            IR_FILES.append(ir)
    tc_all(*units, app=True)
    elf = OUT / "omni.elf"
    # unreferenced functions (each in its own section: -ffunction-sections) are dropped: the DSP keeps
    # mono reference paths for the host tests that the firmware no longer calls
    tc("pi32v2/bin/ld", "--gc-sections", "-e", "_start", "-T", FW / "app.ld", *objs, "-o", elf, app=True)
    for sect in ("text.bin", "data.bin", "ramtext.bin"):
        (OUT / sect).unlink(missing_ok=True)
    *_, syms, dis, rt, r3 = tc_all(("common/bin/objcopy", "-O", "binary", "-j", ".text", elf, OUT / "text.bin"),
                                   ("common/bin/objcopy", "-O", "binary", "-j", ".data", elf, OUT / "data.bin"),
                                   ("common/bin/objcopy", "-O", "binary", "-j", ".ram_text", elf, OUT / "ramtext.bin"),
                                   ("common/bin/objdump", "-t", elf),
                                   ("common/bin/objdump", "-d", elf),
                                   ("common/bin/objdump", "-d", "-j", ".ram_text", elf),
                                   ("common/bin/objdump", "-d", "-mcpu=r3", elf), app=True)   # (the stack check's: r3
    if OPEN:                                                                      # decodes the FPU's and the tables' ends)
        dis, rt, r3 = open_dis(dis, syms), open_dis(rt, syms), open_dis(r3, syms)
    (OUT / "omni.dis").write_text(dis)
    (OUT / "omni_r3.dis").write_text(r3)

    def symv(name):
        return int(re.search(r"^([0-9a-f]+) .*\s" + name + r"$", syms, re.M).group(1), 16)
    img = bytearray((OUT / "text.bin").read_bytes())
    # .ram_text and .data follow .text at their load addresses; crt0 copies them by words
    for sect, lname in (("ramtext.bin", "_rt_load"), ("data.bin", "_data_load")):
        load = symv(lname)
        if load % 4:
            raise SystemExit(f"{lname} {load:#x} is not word aligned")
        blob = (OUT / sect).read_bytes() if (OUT / sect).exists() else b""
        if blob:
            if load - APP_XIP < len(img):
                raise SystemExit(f"{lname} overlaps the image")
            img += b"\xff" * (load - APP_XIP - len(img))
            img += blob
    img += b"\xff" * (-len(img) % 4)
    (OUT / "omni.bin").write_bytes(img)
    return bytes(img), syms, dis, rt


def symv_safe(syms, name):
    m = re.search(r"^([0-9a-f]+) .*\s" + name + r"$", syms, re.M)
    return int(m.group(1), 16) if m else 0


def mul64_near_loads(dis, window=4):
    """functions with a load in flight beside a 32x32->64-bit multiply (rN_rM = rA * rB): one up to two instructions
    before it, or one after it before its product is used. On the FM-1 such code now and then leaves a register a bit off
    (felucca-bsp docs/CPU.md); a multiply in a helper of its own (noinline) is clear of it. fm1-base's (MPL-2.0)"""
    found, fn, body = [], "", []

    def scan():
        for i, ins in enumerate(body):
            m = re.match(r"(r\d+)_(r\d+) [+-]?= r\d+ \* r\d+", ins)
            if not m:
                continue
            if any(re.search(r"= [hbd]?\[", b) for b in body[max(0, i - 2):i] if not re.search(r"\bcall\b", b)):
                return True
            for b in body[i + 1:i + 1 + window]:
                if any(re.search(r"(?<![A-Za-z0-9])" + r + r"(?![0-9])", b) for r in m.groups()):
                    break                       # the product used: the multiply has finished
                if re.search(r"= [hbd]?\[", b):
                    return True
        return False

    for ln in dis.splitlines() + ["end:"]:
        mm = LINE.match(ln)
        if mm:
            body.append(mm.group(3))
            continue
        m2 = re.match(r"^([A-Za-z_.$][\w.$]*):$", ln.strip())
        if m2 and not m2.group(1).startswith(".GJT"):   # (a jump table's piece: still the function before it)
            if scan():
                found.append(fn)
            fn, body = m2.group(1), []
    return found


def check(img, syms, dis, rt):
    errors, notes = [], []
    m = re.search(r"^([0-9a-f]+) .*\s_start$", syms, re.M)
    if not m or int(m.group(1), 16) != APP_XIP:
        errors.append(f"_start is not at {APP_XIP:#x}")
    if img[:4] != bytes.fromhex("04818000"):
        errors.append(f"image starts with {img[:4].hex()}, not the entry stub")
    # the second core's loop (.c1_text, _c1_start.._c1_end) calls its job through a register and nothing else: it runs
    # only while CPU0 waits for it in the audio interrupt, and CPU0 turns the flash off only with interrupts off
    c1 = [int(mm2.group(1), 16) for n in ("_c1_start", "_c1_end")
          for mm2 in [re.search(r"^([0-9a-f]+) .*\s" + n + r"$", syms, re.M)] if mm2]
    def in_c1(ln):
        mm2 = LINE.match(ln)
        return len(c1) == 2 and mm2 is not None and c1[0] <= int(mm2.group(1), 16) < c1[1]
    c1_calls = [ln for ln in rt.splitlines() if re.search(r"\bcall\b", ln) and in_c1(ln)]
    if [ln for ln in c1_calls if not re.search(r"\bcall r\d+\b", ln)] or len(c1_calls) > 1:
        errors.append(f".c1_text calls more than its job: {c1_calls[:3]}")
    # .app_ram (inside .ram_text, _ar_start.._ar_end): the audio's hot loop, in RAM for speed with the flash on (fm1-base's
    # PLAT_RAM_CODE). It may call: the linker refuses a direct call that would leave RAM, a call through a pointer is a
    # DR_FAR one (drone.c). The rest of .ram_text runs with the flash off and calls nothing.
    ar = [int(m.group(1), 16) if m else 0 for m in
          (re.search(r"^([0-9a-f]+) .*\s" + n + r"$", syms, re.M) for n in ("_ar_start", "_ar_end"))]
    rt_calls = []
    for ln in rt.splitlines():
        mm = LINE.match(ln)
        if not mm or not re.search(r"\bcall", ln):
            continue
        if ar[0] <= int(mm.group(1), 16) < ar[1] or in_c1(ln):
            pass
        else:
            rt_calls.append(ln)
    if rt_calls:                    # RAM code runs with the flash off: no calls into XIP
        errors.append(f".ram_text contains calls: {rt_calls[:3]}")
    else:
        notes.append(f".ram_text: {len([ln for ln in rt.splitlines() if LINE.match(ln)])} insns, no calls outside "
                     f".app_ram ({ar[1] - ar[0]} B of RAM code for speed)")
    # and it reads nothing there: a constant or a switch's table the compiler left in the flash would be read with it off
    flash = []
    for ln in rt.splitlines():
        mm = LINE.match(ln)
        if mm and not ar[0] <= int(mm.group(1), 16) < ar[1] and not in_c1(ln):
            flash += [ln.strip() for v in re.findall(r"(?<![\w.])(0x[0-9a-f]+|-?\d{7,})", re.sub(r"<[^>]*>", "", mm.group(3)))
                      if 0x02000000 <= int(v, 0) & 0xFFFFFFFF < 0x02100000]
    if flash:
        errors.append(f".ram_text reads the flash it runs without: {flash[:3]}")
    mul64 = mul64_near_loads(dis)
    if mul64:
        errors.append(f"64-bit multiplies beside loads (felucca-bsp docs/CPU.md: a register a bit off now and then; move "
                      f"each to a noinline function): {', '.join(mul64[:8])}")
    if not flash and not mul64:
        notes.append("no flash read in code that runs without it, no 64-bit multiply beside a load")
    if symv_safe(syms, "_rt_end") - 0x01C00000 > RT_LEN:
        errors.append(f"RAM code past its {RT_LEN // 1024} KB region")
    if os.environ.get("OM_PLAITS", "1") == "1" and os.environ.get("OM_RAM_CODE", "1") == "1":
        far = [n for n in PL_RAM if not ar[0] <= symv_safe(syms, re.escape(n)) < ar[1]]
        if far:
            errors.append(f"engine code not in RAM (a name changed?): {far}")
    for ln in dis.splitlines():     # nothing may call or load an address in the chip ROM
        mm = LINE.match(ln)
        if not mm:
            continue
        for v in re.findall(r"= (-?\d+) <|call -?\d+ <[^:>]*: ([0-9a-f]+) >", mm.group(3)):
            val = (int(v[0]) & 0xFFFFFFFF) if v[0] else int(v[1], 16) & 0xFFFFFFFF
            if 0xFFC00000 <= val < 0xFFD00000:
                errors.append(f"reference to ROM address {val:#010x}")
    if len(img) > APP_SLOT:
        errors.append(f"image {len(img)} B exceeds the app slot")
    # the FPU is single precision; a soft-double routine in the image means a double crept in
    soft = sorted(set(re.findall(r"\s(__(?:add|sub|mul|div|neg|cmp|eq|ne|lt|le|gt|ge|un|extendsf|truncdf|fixdf|fixunsdf|floatsidf|floatunsidf|floatdidf)\w*df\w*)$", syms, re.M)))
    if soft:
        errors.append(f"soft-double routines linked: {soft[:6]} (a double in the code)")
    else:
        notes.append("no soft-double routines (single-precision FPU only)")

    def sym(name):
        mm = re.search(r"^([0-9a-f]+) .*\s" + name + r"$", syms, re.M)
        return int(mm.group(1), 16) if mm else 0
    regions = memory_regions((FW / "app.ld").read_text())
    ram_org, ram_max = regions["RAM"]
    pool_max = regions["POOL"][1]
    bss = sym("_bss_end") - ram_org
    pool = sym("_pool_end") - sym("_pool_start")
    notes.append(f"image {len(img)} B; RAM .data+.bss {bss} B of {ram_max}; pool {pool} B of {pool_max}")
    # NOINIT's spare room (plat.h OM_SPARE): what's past the reset-kept records; the linker refuses an overflow
    spare = sym("_spare_end") - sym("_spare_start")
    spare_max = sum(regions["NOINIT"]) - sym("_spare_start") if sym("_spare_start") else 0
    notes.append(f"spare room {spare} B of {spare_max}")
    # the numbers a PR's budget line compares with main's (tools/budget.py)
    (OUT / "budget.json").write_text(json.dumps({"image": len(img), "ram": bss, "ram_max": ram_max,
                                                 "pool": pool, "pool_max": pool_max,
                                                 "spare": spare, "spare_max": spare_max}) + "\n")
    if bss > ram_max:
        errors.append("RAM region overflow")
    # OM_TRY=1: a test build only (Evan, 2026-11-21, the Plaits try), never a release or a PR to main
    pool_min = 1024 if os.environ.get("OM_TRY") == "1" else 8192
    if pool_max - pool < pool_min:                # keep >= 8 KiB of the pool spare
        errors.append(f"pool headroom {pool_max - pool} B < {pool_min} B")
    st_errors, st_notes = stack_check(sym)
    return errors + st_errors, notes + st_notes


def memory_regions(script):
    """a linker script's MEMORY regions: {name: (origin, length)} (lengths in hex, decimal or K; fm1-base's)"""
    block = re.search(r"\bMEMORY\s*\{(.*?)\}", script, re.S)

    def num(v):
        return int(v[:-1]) * 1024 if v.endswith("K") else int(v, 0)
    return {m.group(1): (num(m.group(2)), num(m.group(3))) for m in re.finditer(
        r"^\s*(\w+)\s*\([a-z]+\)\s*:\s*ORIGIN\s*=\s*(\w+)\s*,\s*LENGTH\s*=\s*(\w+)", block.group(1), re.M)}


def stack_check(sym):
    """CPU0's two stacks (app.ld): their static worst (fm1-base's tools/stack_depth.py: the deepest call path's frames,
    the interrupts nested at their worst) with its margin (the worst and 25 % or 1 KiB, the larger) against their
    sizes. Anything it cannot bound (a recursion, a variable frame, an indirect call it cannot follow, a table read
    as code) fails the build, as in fm1-base."""
    import stack_depth
    irs = [p.read_text(errors="replace") for p in IR_FILES]
    if not irs:
        return ["stack check: no optimised IR"], []
    r = stack_depth.analyse((OUT / "omni_r3.dis").read_text(), stack_depth.elf_words(OUT / "omni.elf"), irs)
    errors, notes = [], []
    bad = {k: v for k, v in r["notes"].items() if v and k in ("recursion", "var", "indirect, all taken")}
    if stack_depth.STRADDLE:
        bad["tables' ends"] = stack_depth.STRADDLE[:8]
    for k, v in bad.items():
        errors.append(f"stack check: {k}: {', '.join(sorted(v)[:8])} (not bounded: tools/stack_depth.py)")
    for what, d, path, size in (("main", r["main"][0], r["main"][1], sym("_ustack_top") - sym("_ustack_lo")),
                                ("interrupt", r["irq_total"], [p[2][-1] for p in r["irq"] if p[2]],
                                 sym("_sstack_top") - sym("_sstack_lo"))):
        line = f"{what} stack: {d:,} B at most (static) of {size:,} ({' > '.join(path[-4:])})"
        if stack_depth.need(d) > size:
            errors.append(f"{line}: {stack_depth.need(d):,} B wanted with the margin (app.ld)")
        else:
            notes.append(line)
    return errors, notes


# Every hardware register access lives in hal/. In src/ and loader/ (comments stripped):
#  - no volatile pointer cast, except of a C object's address (`*(volatile T *)&x`: a read-once
#    of a RAM flag shared with an ISR, e.g. usb.c ota_wire_send);
#  - no literal in a register or reserved window (core SFRs 0x10000-0x13FFF, SFC 0x40000-0x43FFF,
#    GPIO/IOMAP 0x50000-0x51FFF, CPU 0x1EE0000-0x1EEFFFF, RAM top 0x01C7F000- (boot info,
#    mailbox, vectors), XIP 0x02000000-0x020FFFFF);
#  - no inline asm, except the empty compiler barrier RING_PUBLISH() (emits no instruction);
#  - no HAL register macro (a hal/ #define that is, or expands to, a volatile access).
# Linker symbols (_bss_start[], _rt_load[], ...) are plain C objects and pass.
MMIO_LIT = re.compile(r"\b0x0*(1[0-3][0-9a-f]{3}|4[0-3][0-9a-f]{3}|5[01][0-9a-f]{3}|1ee[0-9a-f]{4}|"
                      r"1c7f[0-9a-f]{3}|20[0-9a-f]{5})u?l?\b", re.I)
MMIO_CAST = re.compile(r"\(\s*(?:const\s+)?volatile\b[^()]*\*\s*\)(?!\s*&)")
MMIO_ASM = re.compile(r"\b(?:__asm__|asm)\b(?!\s+volatile\s*\(\s*\"\"\s*:::\s*\"memory\"\s*\))")


def mmio_check():
    def strip(s):
        s = re.sub(r"/\*.*?\*/", lambda m: "\n" * m.group(0).count("\n"), s, flags=re.S)
        return re.sub(r"//[^\n]*", "", s)
    defs = {}
    for h in sorted((FW / "hal").glob("*.h")):
        for m in re.finditer(r"^#define\s+(\w+)(?:\([^)]*\))?\s+(.*)$", strip(h.read_text()), re.M):
            defs[m.group(1)] = m.group(2)
    regs = {n for n, b in defs.items() if re.search(r"\bvolatile\b", b)}
    while True:                                   # macros built on register macros (FM1_WR_LIMIT_H -> FM1_X2)
        more = {n for n, b in defs.items() if n not in regs and set(re.findall(r"\w+", b)) & regs}
        if not more:
            break
        regs |= more
    errors = []
    for f in sorted([*(FW / "src").rglob("*.[ch]"), *(FW / "loader").glob("*.c")]):
        for no, ln in enumerate(strip(f.read_text()).splitlines(), 1):
            where = f"{f.relative_to(FW)}:{no}"
            for rx, what in ((MMIO_LIT, "register/window address"), (MMIO_CAST, "volatile pointer cast"),
                             (MMIO_ASM, "inline asm")):
                m = rx.search(ln)
                if m:
                    errors.append(f"{where}: {what} outside hal/ ({m.group(0).strip()}); add a hal/ helper")
            used = set(re.findall(r"\b[A-Z_][A-Z0-9_]*\b", ln)) & regs
            if used:
                errors.append(f"{where}: HAL register macro {sorted(used)[0]} outside hal/; use a hal/ helper")
    return errors


def main():
    global PRODUCT, VERSION
    ap = argparse.ArgumentParser()
    ap.add_argument("--release", metavar="X.Y[.Z]", help="release build: identity FM-1_8XXYYZZ, version string X.Y[.Z]")
    ap.add_argument("--sdk", type=Path, help="JieLi AC79 SDK checkout (default: $AC79_SDK)")
    a = ap.parse_args()
    if TOOLCHAIN not in ("open", "jieli"):
        raise SystemExit(f"OM_TOOLCHAIN={TOOLCHAIN}: open (the default) or jieli")
    print("compiler:", open_tc().parent.name if OPEN else "JieLi's")
    name = "omni.fwsc"
    if a.release:
        # identity FM-1_8 + major, minor, patch as two digits each (0.1 -> FM-1_8000100): FM-1 is the
        # model the update tools match on; the number is ours (X0X is FM-1_9...). Digits only after the
        # underscore, as the tools parse it.
        m = re.fullmatch(r"(\d{1,2})\.(\d{1,2})(?:\.(\d{1,2}))?(-[A-Za-z0-9]+)?", a.release)
        if not m:
            raise SystemExit(f"--release {a.release}: use X.Y[.Z][-suffix], up to two digits each")
        PRODUCT = "FM-1_8%02d%02d%02d" % (int(m[1]), int(m[2]), int(m[3] or 0))
        VERSION = a.release.upper().replace("-", " ")   # "0.1-beta": the startup screen's "niagara-drift 0.1 beta"
        name = f"niagara-drift-{a.release}.fwsc"
    fm1pkg_make.SDK = a.sdk
    for rel, sha in SDK_SHA256.items():          # fail early without the SDK
        if hashlib.sha256(fm1pkg_make.sdk_file(rel)).hexdigest() != sha:
            print(f"warning: SDK {rel} differs from AC79NN_SDK_V1.2.1; the package will not match the reference")
    OUT.mkdir(parents=True, exist_ok=True)
    with ThreadPoolExecutor(2) as ex:
        gen, ldr = ex.submit(generate), ex.submit(build_loader)
        gen.result()
        ota = ldr.result()
    img, syms, dis, rt = build_app()
    errors, notes = check(img, syms, dis, rt)
    hal_err = mmio_check()
    errors += hal_err
    if not hal_err:
        notes.append("register access: hal/ only (src/, loader/ clean)")
    for n in notes:
        print("  ok   ", n)
    for e in errors:
        print("  FAIL ", e)
    if errors:
        raise SystemExit("build: checks failed")
    pkg = fm1pkg_make.ufw(fm1pkg_make.flash_image(img, fm1pkg_make.KEY), ota, PRODUCT)
    (OUT / name).write_bytes(pkg)
    print(f"app      {OUT / 'omni.bin'}  {len(img)} B")
    print(f"loader   {LDR / 'ota.bin'}  {len(ota)} B")
    print(f"package  {OUT / name}  {len(pkg)} B, identity {PRODUCT}")
    return 0


if __name__ == "__main__":
    sys.exit(main())
