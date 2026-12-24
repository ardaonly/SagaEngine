# SPDX-License-Identifier: MPL-2.0
"""Conan pre-build hook that keeps old ConanCenter recipes building with
current CMake and on hosts without /bin/pwd.

The same hook ships inside shell.nix for the Nix shell; CI on plain Ubuntu
copies this file into ~/.conan2/extensions/hooks/.

1. autoconf configure scripts that call /bin/pwd use plain pwd instead.
2. cmake_minimum_required(VERSION < 3.5) is raised to 3.5, which CMake 4
   requires.
3. include(CMakeDetermineCompileFeatures) and cmake_determine_compile_features()
   are dropped; CMake 3.30 removed that internal module, and old recipes
   still use it.
"""
import os, re, stat

def pre_build(conanfile):
    _install_cmake_shims(conanfile)
    seen = set()
    for folder in _candidates(conanfile):
        real = os.path.realpath(folder)
        if real in seen:
            continue
        seen.add(real)
        for root, _dirs, files in os.walk(real):
            if "configure" in files:
                _fix_configure(conanfile, os.path.join(root, "configure"))
            for f in files:
                if f == "CMakeLists.txt" or f.endswith(".cmake"):
                    _fix_cmake(conanfile, os.path.join(root, f))

def _install_cmake_shims(conanfile):
    gen_dir = getattr(conanfile, "generators_folder", None) or ""
    if not gen_dir or not os.path.isdir(gen_dir):
        return
    shim = os.path.join(gen_dir, "CMakeDetermineCompileFeatures.cmake")
    if not os.path.exists(shim):
        try:
            with open(shim, "w") as fh:
                fh.write("macro(cmake_determine_compile_features lang)\nendmacro()\n")
            conanfile.output.info("[nixos-fix] installed cmake shim: " + shim)
        except OSError as exc:
            conanfile.output.warning("[nixos-fix] cannot install cmake shim: " + str(exc))

def _append_dir(dirs, d):
    if d and os.path.isdir(d) and d not in dirs:
        dirs.append(d)

def _append_project_ancestors(dirs, d):
    cur = os.path.realpath(d)
    for _ in range(3):
        parent = os.path.dirname(cur.rstrip(os.sep))
        if not parent or parent == cur:
            return
        if (os.path.exists(os.path.join(parent, "CMakeLists.txt")) or
                os.path.exists(os.path.join(parent, "configure"))):
            _append_dir(dirs, parent)
        cur = parent

def _candidates(conanfile):
    dirs = []
    for attr in ("source_folder", "build_folder"):
        d = getattr(conanfile, attr, None) or ""
        if d and os.path.isdir(d):
            _append_dir(dirs, d)
            _append_project_ancestors(dirs, d)
            sibling = os.path.join(os.path.dirname(d.rstrip(os.sep)), "src")
            _append_dir(dirs, sibling)
    return dirs

def _rewrite(conanfile, path, patched, original):
    if patched == original:
        return
    try:
        mode = os.stat(path).st_mode
        os.chmod(path, mode | stat.S_IWRITE)
        with open(path, "w", encoding="utf-8") as fh:
            fh.write(patched)
        os.chmod(path, mode)
        conanfile.output.info("[nixos-fix] patched " + path)
    except OSError as exc:
        conanfile.output.warning("[nixos-fix] cannot patch " + path + ": " + str(exc))

def _fix_configure(conanfile, path):
    try:
        raw = open(path, "rb").read()
        text = raw.decode("utf-8", errors="replace")
        _rewrite(conanfile, path, text.replace("/bin/pwd", "pwd"), text)
    except OSError:
        pass

def _fix_cmake(conanfile, path):
    try:
        text = open(path, encoding="utf-8", errors="replace").read()

        def _bump(m):
            parts = [int(x) for x in m.group(2).split(".")]
            while len(parts) < 2:
                parts.append(0)
            if tuple(parts[:2]) < (3, 5):
                return m.group(1) + "3.5"
            return m.group(0)

        patched = re.sub(
            r"(cmake_minimum_required\s*\(\s*VERSION\s+)(\d+\.\d+(?:\.\d+)?)",
            _bump,
            text,
            flags=re.IGNORECASE,
        )
        # Remove internal CMake module removed in CMake 4.x
        patched = re.sub(
            r"^\s*include\s*\(\s*CMakeDetermineCompileFeatures\s*\)\s*\n?",
            "",
            patched,
            flags=re.IGNORECASE | re.MULTILINE,
        )
        patched = re.sub(
            r"^\s*cmake_determine_compile_features\s*\([^)]*\)\s*\n?",
            "",
            patched,
            flags=re.IGNORECASE | re.MULTILINE,
        )
        _rewrite(conanfile, path, patched, text)
    except OSError:
        pass
