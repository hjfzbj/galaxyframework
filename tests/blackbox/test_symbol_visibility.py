#!/usr/bin/env python3
"""
GalaxyFramework symbol-visibility blackbox test (E-21) + CR-sym-1.

E-21 (P2): verify that only GALAXY_API-annotated symbols are exported from
the built artifacts; internal symbols are hidden by default
(-fvisibility=hidden, section 9.2).

CR-sym-1 (P1): verify CMakeLists.txt sets CXX_VISIBILITY_PRESET hidden across
all framework modules (section 9 build spec).

This is a static-analysis test (no server process needed): it inspects the
built galaxy_server binary and test_plugin.so with `nm`, and greps the
CMakeLists.txt files for the visibility setting.

Pass criteria:
  - galaxy_server: zero `galaxy::` symbols in the dynamic symbol table
    (nm -D). The only exported T symbols allowed are libc/libcrypto
    compatibility shims (arc4random_buf, explicit_bzero).
  - test_plugin.so: only galaxy_plugin_init / galaxy_plugin_shutdown exported
    (the plugin ABI entry points).
  - All framework module CMakeLists.txt set CXX_VISIBILITY_PRESET hidden.
"""

import os
import re
import subprocess
import sys

# ---------------------------------------------------------------------------
# Configuration
# ---------------------------------------------------------------------------
# ---------------------------------------------------------------------------
# Portable runtime-directory resolution.
#
# The original script hard-coded a previous validator's sandbox path
# (/workspace/install-*/linux-x64-gcc), which does not exist anywhere else.
# We now resolve the runtime directory from the GALAXY_SERVER_DIR env var,
# falling back to scanning install-*/{triplet}/ under the repo root.
# Executable name and plugin suffix are chosen by PROBING REAL FILES, not by
# os.name: MSYS2's /usr/bin/python reports os.name == "posix" even on Windows,
# which would pick "galaxy_server" instead of "galaxy_server.exe".
# ---------------------------------------------------------------------------
def _find_server_dir():
    env = os.environ.get("GALAXY_SERVER_DIR", "").strip()
    if env:
        return os.path.abspath(env)
    here = os.path.dirname(os.path.abspath(__file__))
    repo = os.path.dirname(os.path.dirname(here))
    best = None
    for inst in sorted(os.listdir(repo)) if os.path.isdir(repo) else []:
        if not inst.startswith("install-"):
            continue
        base = os.path.join(repo, inst)
        if not os.path.isdir(base):
            continue
        for t in sorted(os.listdir(base)) if os.path.isdir(base) else []:
            cand = os.path.join(base, t)
            if os.path.isfile(os.path.join(cand, "galaxy_server")) or \
               os.path.isfile(os.path.join(cand, "galaxy_server.exe")):
                if os.environ.get("GALAXY_BUILD_FLAVOUR", "") in inst:
                    return cand
                if best is None:
                    best = cand
    return best


def _pick_server_bin(d):
    for n in ("galaxy_server.exe", "galaxy_server"):
        p = os.path.join(d, n)
        if os.path.isfile(p):
            return p
    return os.path.join(d, "galaxy_server.exe" if os.name == "nt"
                        else "galaxy_server")


def _pick_plugin_suffix(d):
    plug = os.path.join(d, "plugins")
    for s in (".dll", ".so", ".dylib"):
        if os.path.isfile(os.path.join(plug, "test_plugin" + s)):
            return s
    return ".dll" if os.name == "nt" else ".so"


SERVER_DIR = _find_server_dir()

def _find_build_dir():
    """Locate the CMake build tree that contains libgalaxy_core.a.

    The build directory name is not fixed (build-debug / build-release /
    build-tsan ...). We prefer the flavour implied by GALAXY_BUILD_FLAVOUR or
    by the runtime directory we resolved, then fall back to any build-*/ that
    actually contains the archive -- so the test works whether you built
    Debug, Release, or something else.
    """
    flavour = os.environ.get("GALAXY_BUILD_FLAVOUR", "").strip()
    if not flavour and SERVER_DIR:
        # install-release/... -> "release"
        inst = os.path.basename(os.path.dirname(SERVER_DIR))
        if inst.startswith("install-"):
            flavour = inst[len("install-"):]
    cands = []
    if flavour:
        cands.append(os.path.join(REPO_ROOT, "build-" + flavour))
    cands += [os.path.join(REPO_ROOT, d) for d in ("build-debug",
                                                   "build-release")]
    try:
        for d in sorted(os.listdir(REPO_ROOT)):
            if d.startswith("build-"):
                cands.append(os.path.join(REPO_ROOT, d))
    except OSError:
        pass
    seen = set()
    for c in cands:
        if c in seen or not os.path.isdir(c):
            continue
        seen.add(c)
        if os.path.isfile(os.path.join(c, "lib", "libgalaxy_core.a")):
            return c
    return cands[0] if cands else os.path.join(REPO_ROOT, "build-debug")


if SERVER_DIR is None or not os.path.isdir(SERVER_DIR):
    print("[FATAL] cannot find the server runtime directory "
          "(install-*/{triplet}/). Set GALAXY_SERVER_DIR.")
    sys.exit(2)
PLUGIN_SUFFIX = _pick_plugin_suffix(SERVER_DIR)
SERVER_BIN = _pick_server_bin(SERVER_DIR)
REPO_ROOT = os.path.dirname(os.path.dirname(
    os.path.dirname(os.path.abspath(__file__))))

PLUGIN_SO = SERVER_DIR + "/plugins/test_plugin" + PLUGIN_SUFFIX
BUILD_DIR = _find_build_dir()
SRC_DIR = os.path.join(REPO_ROOT, "src")
EXAMPLES_DIR = os.path.join(REPO_ROOT, "examples")

# Plugin ABI entry points (the only symbols a plugin should export).
PLUGIN_ENTRY_SYMBOLS = {"galaxy_plugin_init", "galaxy_plugin_shutdown"}

# ---------------------------------------------------------------------------
# Test result recording
# ---------------------------------------------------------------------------

RESULTS = []


def record(test_id, status, detail):
    RESULTS.append((test_id, status, detail))
    print(f"  [{test_id}] {status}: {detail}")


def run_cmd(args):
    """Run a command, return (returncode, stdout, stderr)."""
    try:
        p = subprocess.run(args, capture_output=True, text=True, timeout=30)
        return p.returncode, p.stdout, p.stderr
    except (subprocess.TimeoutExpired, FileNotFoundError) as e:
        return -1, "", str(e)


# ---------------------------------------------------------------------------
# E-21: nm-based symbol inspection
# ---------------------------------------------------------------------------

# Symbol-dump tool.
#
# The tricky part is that "a tool named nm exists" is NOT enough -- it must
# also understand the FILE FORMAT at hand. On MSYS2 this bites hard:
#   * /ucrt64/bin/nm.exe   (mingw-w64 binutils) -- reads PE (.exe/.dll)
#   * /usr/bin/nm          (MSYS2 runtime build) -- ELF only; on a PE image it
#                          exits 0 with NO output, which looks exactly like
#                          "the binary exports nothing" but is really
#                          "this tool cannot read this file".
# Earlier versions picked whichever `nm` came first on PATH and then reported
# a misleading "symbol table is empty". We now PROBE every candidate against
# the actual file and use the first one that yields symbols.
SYMBOL_TOOL = None
SYMBOL_TOOL_KIND = None
_LAST_TOOL = [None]


def _msys2_prefixes():
    """MSYS2-style toolchain roots.

    Native Windows Python does not translate POSIX paths such as "/ucrt64",
    so also probe the usual install roots (and MSYSTEM_PREFIX when set).
    """
    roots = []
    envp = os.environ.get("MSYSTEM_PREFIX", "").strip()
    if envp:
        roots.append(envp.replace("\\", "/"))
    for drive in ("C:", "D:"):
        for base in ("msys64", "msys2"):
            for sub in ("ucrt64", "mingw64", "clang64", "mingw32"):
                roots.append(f"{drive}/{base}/{sub}")
    for sub in ("ucrt64", "mingw64", "clang64", "mingw32"):
        roots.append("/" + sub)
    return roots


def _candidate_tools():
    """Ordered list of candidate symbol-dump commands."""
    cands = []
    override = os.environ.get("GALAXY_NM", "").strip()
    if override:
        cands.append((override, "nm"))
    override_obj = os.environ.get("GALAXY_OBJDUMP", "").strip()
    if override_obj:
        cands.append((override_obj, "objdump"))
    # mingw-w64 / clang toolchains first: their nm/objdump handle PE images.
    seen = set()
    for prefix in _msys2_prefixes():
        for name, kind in (("nm.exe", "nm"), ("objdump.exe", "objdump")):
            p = prefix + "/bin/" + name
            if p in seen:
                continue
            seen.add(p)
            if os.path.isfile(p):
                cands.append((p, kind))
    for name in ("nm", "nm.exe", "llvm-nm", "llvm-nm.exe"):
        cands.append((name, "nm"))
    for name in ("objdump", "objdump.exe"):
        cands.append((name, "objdump"))
    return cands


def _probe_tool(cmd, kind, binary):
    """Try `cmd` on `binary`. Returns (symbols, err)."""
    is_archive = binary.endswith(".a") or binary.endswith(".lib")
    if kind == "nm":
        if is_archive:
            rc, out, err = run_cmd([cmd, binary])
        else:
            rc, out, err = run_cmd([cmd, "-D", "--defined-only", binary])
            if rc != 0 or not out.strip():
                # MinGW nm may reject -D on PE; plain nm still lists exports.
                rc, out, err = run_cmd([cmd, "--defined-only", binary])
        if rc != 0:
            return None, ("%s exited %d on %s (%s)" % (
                cmd, rc, os.path.basename(binary), (err or "").strip()[:100]))
        symbols = set()
        for line in out.splitlines():
            parts = line.split()
            if len(parts) >= 3:
                sym_type, sym_name = parts[-2], parts[-1]
            elif len(parts) == 2:
                sym_type, sym_name = parts
            else:
                continue
            symbols.add((sym_type, sym_name))
        return symbols, None
    # objdump: -T prints the dynamic symbol table (ELF).
    rc, out, err = run_cmd([cmd, "-T", binary])
    if rc != 0:
        return None, ("%s exited %d on %s (%s)" % (
            cmd, rc, os.path.basename(binary), (err or "").strip()[:100]))
    symbols = set()
    for line in out.splitlines():
        parts = line.split()
        if len(parts) >= 7 and parts[-2] in (".text", ".init", ".fini"):
            sym_type = "T" if "F" in parts[3] else parts[3]
            symbols.add((sym_type, parts[-1]))
    return symbols, None


def _is_pe_image(binary):
    try:
        with open(binary, "rb") as f:
            return f.read(2) == b"MZ"
    except OSError:
        return False


def _pe_export_symbols(binary):
    """Parse the PE export table with objdump -p.

    MinGW ld's PE output has no ELF-style dynamic symbol table: `nm -D` on a
    .exe/.dll prints "no symbols", and plain `nm` lists every statically linked
    symbol (local + global), which is NOT what the loader sees. The loader
    (and E-21's "exported symbols" contract) is the PE export directory, which
    objdump -p renders as the `[Ordinal/Name Pointer] Table`.

    Returns (symbols, err):
      (set, None)  -- PE parsed; set may legitimately be empty (no exports)
      (None, err)  -- no objdump available or none could parse the PE
    """
    tried = []
    for cmd, kind in _candidate_tools():
        if kind != "objdump":
            continue
        rc, out, err = run_cmd([cmd, "-p", binary])
        if rc != 0 or "file format pei" not in out.lower():
            tried.append((err or out or "rc=%d" % rc).strip()[:100])
            continue
        symbols = set()
        in_table = False
        for line in out.splitlines():
            if "[Ordinal/Name Pointer] Table" in line:
                in_table = True
                continue
            if not in_table:
                continue
            m = re.match(
                r"^\s*\[\s*\d+\]\s+\+base\[\s*\d+\]\s+[0-9a-fA-F]+\s+(\S+)\s*$",
                line)
            if m:
                symbols.add(("T", m.group(1)))
        return symbols, None
    if not tried:
        return None, "no objdump tool available"
    return None, "no objdump could parse PE (%s)" % "; ".join(tried[:3])


def get_defined_dynamic_symbols(binary):
    """Dump exported/dynamic symbols from `binary`. Returns (symbols, err).

    On PE images this is the PE export table (see _pe_export_symbols); on ELF
    it is the dynamic symbol table via nm -D. Probes every candidate tool
    against the real file. Outcomes:

      (set, None)   -- inspected successfully (set may be empty on PE)
      ({}, None)    -- read fine, genuinely empty (ELF)
      (None, "tool-missing")      -- no candidate tool exists at all
      (None, "no tool could read ...") -- tools exist but none could parse it
    """
    _LAST_TOOL[0] = None
    if (not binary.endswith((".a", ".lib"))) and _is_pe_image(binary):
        symbols, err = _pe_export_symbols(binary)
        if err is None:
            _LAST_TOOL[0] = "objdump -p (PE export table)"
            return symbols, None
        # Fall through to the generic probing below for a clearer error.
    tried = []
    available = False
    for cmd, kind in _candidate_tools():
        rc, out, _ = run_cmd([cmd, "--version"])
        if rc != 0 and not out:
            continue
        available = True
        symbols, err = _probe_tool(cmd, kind, binary)
        if err is None and symbols:
            _LAST_TOOL[0] = cmd
            return symbols, None
        if err is None:
            # Parsed OK but empty -- remember it, keep looking for a better one.
            _LAST_TOOL[0] = cmd
            return set(), None
        tried.append(err)
    if not available:
        return None, "tool-missing"
    return None, ("no tool could read %s; tried: %s" % (
        os.path.basename(binary), "; ".join(tried[:3])))


SYMBOL_TOOL = "probe-at-use-time"
SYMBOL_TOOL_KIND = "auto"


def _skip_reason(err, binary):
    if err == "tool-missing":
        return ("no symbol-dump tool (nm / objdump) found. On Windows run "
                "this from an MSYS2 UCRT64 shell, or set GALAXY_NM=/path/to/nm")
    if err and err.startswith("no tool could read"):
        return (err + " -- install mingw-w64 binutils in MSYS2 "
                "(pacman -S mingw-w64-ucrt-x86_64-binutils) for PE support")
    return ("symbol table of %s is empty -- cannot verify" %
            os.path.basename(binary))


def test_e21_galaxy_server_exports():
    """E-21.a: galaxy_server exports no galaxy:: namespace symbols."""
    print("\n--- E-21.a: galaxy_server dynamic exports ---")
    if not os.path.exists(SERVER_BIN):
        record("E-21.a", "FAIL", f"binary not found: {SERVER_BIN}")
        return
    symbols, err = get_defined_dynamic_symbols(SERVER_BIN)
    if err is not None:
        record("E-21.a", "SKIPPED", _skip_reason(err, SERVER_BIN))
        return
    if not symbols and _is_pe_image(SERVER_BIN):
        # A standalone PE executable with an EMPTY export table is exactly
        # the E-21.a goal (zero framework internals exported).
        record("E-21.a", "PASS",
               f"PE export table empty (0 exports) via {_LAST_TOOL[0]}")
        return
    if not symbols:
        record("E-21.a", "SKIPPED", _skip_reason(err, SERVER_BIN))
        return
    # Filter for T (text/code) symbols that belong to the galaxy namespace.
    # nm -D shows mangled names; galaxy:: mangles as _ZN6galaxy...
    galaxy_syms = [(t, n) for t, n in symbols
                   if "galaxy" in n.lower() or "_ZN6galaxy" in n
                   or "_ZNK6galaxy" in n]
    t_syms = [(t, n) for t, n in symbols if t == "T"]
    t_sym_names = {n for _, n in t_syms}
    # Allowed T exports: libc/libcrypto compatibility shims only.
    # arc4random_buf / explicit_bzero are BoringSSL/OpenSSL compat shims
    # that some libc versions lack; they are not framework symbols.
    allowed = {"arc4random_buf", "explicit_bzero"}
    unexpected_t = t_sym_names - allowed
    ok = (len(galaxy_syms) == 0 and len(unexpected_t) == 0)
    detail = (f"total_defined={len(symbols)} galaxy_ns={len(galaxy_syms)} "
              f"T_symbols={_fmt(t_sym_names)} unexpected_T={_fmt(unexpected_t)}")
    record("E-21.a", "PASS" if ok else "FAIL", detail)


def _fmt(names, limit=6):
    """Short rendering of a symbol list -- never dump hundreds of names."""
    names = sorted(names)
    if not names:
        return "[]"
    if len(names) <= limit:
        return str(names)
    return f"[{len(names)} items: {', '.join(names[:limit])}, ...]"


def test_e21_plugin_exports():
    """E-21.b: the plugin exports the two ABI entry points and leaks none
    of the framework's internal symbols.

    Asserted:
      * both entry points (galaxy_plugin_init / galaxy_plugin_shutdown) are
        present and defined (T) -- otherwise the loader could not resolve
        them;
      * no mangled `galaxy::` symbol is exported. That is the real
        visibility assertion: -fvisibility=hidden (+ GALAXY_API) must keep
        framework internals out of the dynamic table.

    Deliberately NOT asserted: an exact export count. A MinGW-built DLL also
    exports CRT/DllMain/libstdc++ symbols statically linked into it
    (DeleteCriticalSection, _Znwy, ...). That is a toolchain default, not a
    visibility violation, so those extras are informational only.
    """
    print("\n--- E-21.b: test_plugin dynamic exports ---")
    if not os.path.exists(PLUGIN_SO):
        record("E-21.b", "FAIL", f"plugin not found: {PLUGIN_SO}")
        return
    symbols, err = get_defined_dynamic_symbols(PLUGIN_SO)
    if err is not None:
        record("E-21.b", "SKIPPED", _skip_reason(err, PLUGIN_SO))
        return
    if not symbols and _is_pe_image(PLUGIN_SO):
        record("E-21.b", "FAIL",
               "PE plugin DLL export table empty: entry points missing")
        return
    if not symbols:
        record("E-21.b", "SKIPPED", _skip_reason(err, PLUGIN_SO))
        return
    t_syms = {n for t, n in symbols if t == "T"}

    missing = PLUGIN_ENTRY_SYMBOLS - t_syms
    # Itanium-ABI mangling of anything in namespace galaxy: _ZN6galaxy...
    leaked = {n for n in t_syms if "_ZN6galaxy" in n}
    extras = t_syms - PLUGIN_ENTRY_SYMBOLS - leaked

    ok = (not missing) and (not leaked)
    detail = (f"entry_points={sorted(PLUGIN_ENTRY_SYMBOLS & t_syms)} "
              f"missing={sorted(missing)} galaxy_leaked={_fmt(leaked)} "
              f"other_exports={len(extras)} (CRT/stdlib, informational)")
    if not ok:
        detail += (" -- framework internals exported!" if leaked
                   else " -- entry point(s) missing")
    record("E-21.b", "PASS" if ok else "FAIL", detail)


def test_e21_static_lib_internal_symbols():
    """E-21.c: libgalaxy_core.a contains internal galaxy:: symbols (proving
    they exist internally but are hidden from the dynamic table)."""
    print("\n--- E-21.c: libgalaxy_core.a internal symbols (hidden from exports) ---")
    lib = os.path.join(BUILD_DIR, "lib", "libgalaxy_core.a")
    if not os.path.exists(lib):
        # Scan any build-*/lib for the archive before giving up: the tree
        # name (build-debug / build-release / ...) is not fixed.
        found = None
        try:
            for d in sorted(os.listdir(REPO_ROOT)):
                if not d.startswith("build-"):
                    continue
                cand = os.path.join(REPO_ROOT, d, "lib", "libgalaxy_core.a")
                if os.path.isfile(cand):
                    found = cand
                    break
        except OSError:
            pass
        if found:
            lib = found
        else:
            record("E-21.c", "SKIPPED",
                   "libgalaxy_core.a not found under any build-*/lib -- the "
                   "main project must be built first (cmake --build). "
                   f"Probed BUILD_DIR={BUILD_DIR}")
            return
    symbols, err = get_defined_dynamic_symbols(lib)
    if err is not None:
        record("E-21.c", "SKIPPED", _skip_reason(err, lib))
        return
    if not symbols:
        record("E-21.c", "SKIPPED",
               "no symbols in libgalaxy_core.a -- cannot verify")
        return
    galaxy_t = [(t, n) for t, n in symbols
                if " T " in " T " and "_ZN6galaxy" in n]
    # Count defined T symbols that belong to the galaxy namespace (mangled
    # as _ZN6galaxy...). These exist in the static archive but must NOT
    # appear in galaxy_server's dynamic symbol table.
    galaxy_t = sorted(n for t, n in symbols
                      if t == "T" and "_ZN6galaxy" in n)
    ok = len(galaxy_t) > 0
    detail = (f"galaxy:: T symbols in static archive: {len(galaxy_t)} "
              f"(these are internal, hidden from dynamic exports)")
    record("E-21.c", "PASS" if ok else "FAIL", detail)


# ---------------------------------------------------------------------------
# CR-sym-1: CMakeLists.txt visibility setting audit
# ---------------------------------------------------------------------------

def find_cmakelists(root):
    """Yield all CMakeLists.txt under root."""
    for dirpath, _, filenames in os.walk(root):
        for fn in filenames:
            if fn == "CMakeLists.txt":
                yield os.path.join(dirpath, fn)


def test_cr_sym_1_visibility_preset():
    """CR-sym-1: all framework module CMakeLists.txt set
    CXX_VISIBILITY_PRESET hidden."""
    print("\n--- CR-sym-1: CXX_VISIBILITY_PRESET hidden in CMakeLists.txt ---")
    # Collect all framework module CMakeLists.txt (src/ tree).
    cmake_files = list(find_cmakelists(SRC_DIR))
    # Also include examples (plugins) which must hide symbols too.
    cmake_files += list(find_cmakelists(EXAMPLES_DIR))
    if not cmake_files:
        record("CR-sym-1", "FAIL", "no CMakeLists.txt found")
        return

    missing = []
    present = 0
    for cm in cmake_files:
        try:
            with open(cm, "r", errors="replace") as f:
                text = f.read()
        except OSError:
            continue
        # A CMakeLists.txt that builds a library/target should set
        # CXX_VISIBILITY_PRESET hidden. We check files that define a target
        # (add_library / add_executable) and lack the setting.
        has_target = ("add_library" in text or "add_executable" in text)
        has_visibility = "CXX_VISIBILITY_PRESET" in text and "hidden" in text
        if has_target:
            if has_visibility:
                present += 1
            else:
                # Some targets (e.g. proto-only or interface libs) may not
                # need it; flag only real compiled targets.
                if "add_library" in text:
                    missing.append(cm)
    # All compiled libraries must set it. Allow executables to skip (they
    # link static libs whose visibility is already applied).
    real_missing = []
    for cm in missing:
        try:
            with open(cm, "r", errors="replace") as f:
                text = f.read()
        except OSError:
            continue
        # Skip if it only has add_executable (no add_library of compiled code).
        if "add_library" in text:
            real_missing.append(cm)

    ok = (len(real_missing) == 0)
    detail = (f"checked={len(cmake_files)} with_visibility={present} "
              f"missing={len(real_missing)}")
    if real_missing:
        detail += f" missing_files={[os.path.relpath(m) for m in real_missing[:5]]}"
    record("CR-sym-1", "PASS" if ok else "FAIL", detail)


def test_cr_sym_1_galaxy_api_macro():
    """CR-sym-1.b: GALAXY_API export macro is defined and used on public
    classes (section 9.2)."""
    print("\n--- CR-sym-1.b: GALAXY_API export macro usage ---")
    export_h = os.path.join(REPO_ROOT, "cmake", "galaxy_export.h.in")
    if not os.path.exists(export_h):
        record("CR-sym-1.b", "FAIL", f"export macro header not found: {export_h}")
        return
    with open(export_h, "r", encoding="utf-8", errors="replace") as f:
        export_text = f.read()
    has_default_vis = 'visibility("default")' in export_text
    has_declspec = "__declspec(dllexport)" in export_text

    # Count GALAXY_API usages in public headers under src/.
    api_usage_count = 0
    for dirpath, _, filenames in os.walk(SRC_DIR):
        for fn in filenames:
            if fn.endswith((".h", ".hpp", ".hxx")):
                try:
                    with open(os.path.join(dirpath, fn), "r", errors="replace") as f:
                        text = f.read()
                    api_usage_count += text.count("GALAXY_API")
                except OSError:
                    continue
    ok = has_default_vis and has_declspec and api_usage_count > 0
    detail = (f"export_header_has_default_vis={has_default_vis} "
              f"has_declspec={has_declspec} "
              f"GALAXY_API_usages={api_usage_count}")
    record("CR-sym-1.b", "PASS" if ok else "FAIL", detail)


# ===========================================================================
# Main
# ===========================================================================

ALL_TESTS = [
    test_e21_galaxy_server_exports,
    test_e21_plugin_exports,
    test_e21_static_lib_internal_symbols,
    test_cr_sym_1_visibility_preset,
    test_cr_sym_1_galaxy_api_macro,
]


def run_tests():
    print(f"\n{'=' * 60}\nSymbol visibility (E-21 + CR-sym-1)\n{'=' * 60}")
    print(f"  server dir : {SERVER_DIR}")
    print(f"  server bin : {SERVER_BIN}")
    print(f"  plugin     : {os.path.join(SERVER_DIR, 'plugins', 'test_plugin' + PLUGIN_SUFFIX)}")
    print(f"  build dir  : {BUILD_DIR}")
    print(f"  repo root  : {REPO_ROOT}")
    print("  symbol tool: probed at use time (nm/objdump, PE-aware first)")
    print("  (override with GALAXY_NM=/path/to/nm)")
    for t in ALL_TESTS:
        try:
            t()
        except Exception as e:
            import traceback
            traceback.print_exc()
            record(getattr(t, "__name__", "unknown"), "FAIL",
                   f"unhandled exception: {e}")


def main():
    run_tests()
    print(f"\n{'=' * 60}\nSUMMARY\n{'=' * 60}")
    total = len(RESULTS)
    passed = sum(1 for _, st, _ in RESULTS if st == "PASS")
    failed = sum(1 for _, st, _ in RESULTS if st == "FAIL")
    skipped = sum(1 for _, st, _ in RESULTS if st == "SKIPPED")
    for tid, status, detail in RESULTS:
        print(f"  {tid}: {status} — {detail}")
    print(f"\nTotal: {total}  PASS: {passed}  FAIL: {failed}  SKIPPED: {skipped}")
    sys.exit(0 if failed == 0 else 1)


if __name__ == "__main__":
    main()
