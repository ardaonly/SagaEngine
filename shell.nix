# CI infrastructure for the Linux (Nix) build lane, .github/workflows/linux-nix.yml.
# Windows is the primary development host; this shell is not a development
# environment requirement. Changes here should keep that CI job green.
{ pkgs ? import <nixpkgs> {} }:

let
  # The repository pins its .NET SDK in global.json (rollForward disabled):
  # sample SagaPackage.lock files record the hash of the locally built
  # SagaScript.RuntimeBridge.dll, which is only byte-identical across machines
  # when every host compiles it with the same SDK. Use the 10.0.4xx band.
  dotnetSdk = pkgs.dotnetCorePackages.sdk_10_0_4xx or pkgs.dotnet-sdk_10;

  conan = pkgs.conan.overrideAttrs (old: { doCheck = false; doInstallCheck = false; });

  # Conan pre-build hook applied to every package build.  Fixes two NixOS-
  # specific problems before any configure / cmake step runs:
  #
  #  1. autoconf configure scripts hardcode /bin/pwd which does not exist on
  #     NixOS (/bin/ only has sh).  This corrupts top_srcdir in the generated
  #     GNUmakefile, causing targets like `make generated-headers` to vanish.
  #     Fix: replace /bin/pwd with plain pwd (PATH-resolved).
  #
  #  2. CMake 4.x removed compatibility with cmake_minimum_required VERSION < 3.5
  #     and errors out immediately.  Many old ConanCenter recipes carry ancient
  #     CMakeLists.txt (e.g. spirv-cross 1.3.224.0 uses VERSION 2.8).
  #     Some recipes also configure a wrapper CMakeLists.txt one level above the
  #     copied upstream source tree (e.g. glslang's source dir is src, configure
  #     dir is src/..).  Fix: scan the source/build dirs and nearby project
  #     ancestors, then bump any VERSION below 3.5 up to 3.5 in-place.
  nixosConanHook = pkgs.writeText "hook_nixos_fix.py" ''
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
  '';
in

pkgs.mkShell {
  name = "sagaengine-dev";

  packages = [
    conan
    pkgs.cmake
    pkgs.ninja
    pkgs.gcc14
    pkgs.sccache
    dotnetSdk
    pkgs.python3
    pkgs.pkg-config
    pkgs.libGL
    pkgs.xorg.libX11
    pkgs.xorg.libXext
    pkgs.xorg.libXrandr
    pkgs.xorg.libXi
    pkgs.xorg.libXcursor
    pkgs.xorg.libXinerama
    pkgs.wayland
    pkgs.wayland-protocols
    pkgs.libxkbcommon
    pkgs.egl-wayland
    pkgs.xkeyboard_config
    pkgs.vulkan-loader
    pkgs.vulkan-headers
    pkgs.libglvnd
    pkgs.mesa
    # xorg/system Conan package requirements
    pkgs.xorg.libfontenc
    pkgs.xorg.libICE
    pkgs.xorg.libSM
    pkgs.xorg.libXrender
    pkgs.xorg.libXfixes
    pkgs.xorg.libxkbfile
    pkgs.xorg.libXScrnSaver
    pkgs.xorg.libXt
    pkgs.xorg.libXmu
    pkgs.xorg.libXpm
    pkgs.xorg.libXcomposite
    pkgs.xorg.libXdamage
    pkgs.xorg.libXtst
    pkgs.xorg.libXxf86vm
    pkgs.xorg.libXaw
    pkgs.xorg.libXv
    pkgs.xorg.libXvMC
    pkgs.xorg.libXres
    pkgs.xorg.libXpresent
    pkgs.xorg.libXau
    pkgs.xorg.libXdmcp
    pkgs.libuuid.dev
    # XCB - required by xorg/system Conan package (Qt6, SDL2)
    pkgs.xorg.libxcb
    pkgs.xorg.xcbutil
    pkgs.xorg.xcbutilimage
    pkgs.xorg.xcbutilkeysyms
    pkgs.xorg.xcbutilrenderutil
    pkgs.xorg.xcbutilwm
    pkgs.xorg.xcbutilcursor
  ];

  shellHook = ''
    export CC=gcc
    export CXX=g++
    export DOTNET_ROOT="${dotnetSdk}/share/dotnet"
    if [ -f "$PWD/VERSION" ]; then
      export SAGA_ENGINE_VERSION="$(tr -d '[:space:]' < "$PWD/VERSION")"
    else
      export SAGA_ENGINE_VERSION="0.0.0"
    fi

    # Make nix-provided system libraries visible to pkg-config (needed by
    # Conan's egl/system, opengl/system, and xorg/system packages).
    export PKG_CONFIG_PATH="${pkgs.libGL}/lib/pkgconfig:${pkgs.xorg.libX11}/lib/pkgconfig:${pkgs.xorg.libXext}/lib/pkgconfig:${pkgs.xorg.libXrandr}/lib/pkgconfig:${pkgs.xorg.libXi}/lib/pkgconfig:${pkgs.xorg.libXcursor}/lib/pkgconfig:${pkgs.xorg.libXinerama}/lib/pkgconfig:${pkgs.wayland}/lib/pkgconfig:${pkgs.wayland-protocols}/share/pkgconfig:${pkgs.libxkbcommon}/lib/pkgconfig:${pkgs.egl-wayland}/lib/pkgconfig:${pkgs.vulkan-loader}/lib/pkgconfig:${pkgs.libglvnd}/lib/pkgconfig:${pkgs.mesa}/lib/pkgconfig:${pkgs.xorg.libfontenc}/lib/pkgconfig:${pkgs.xorg.libICE}/lib/pkgconfig:${pkgs.xorg.libSM}/lib/pkgconfig:${pkgs.xorg.libXrender}/lib/pkgconfig:${pkgs.xorg.libXfixes}/lib/pkgconfig:${pkgs.xorg.libxkbfile}/lib/pkgconfig:${pkgs.xorg.libXScrnSaver}/lib/pkgconfig:${pkgs.xorg.libXt}/lib/pkgconfig:${pkgs.xorg.libXmu}/lib/pkgconfig:${pkgs.xorg.libXpm}/lib/pkgconfig:${pkgs.xorg.libXcomposite}/lib/pkgconfig:${pkgs.xorg.libXdamage}/lib/pkgconfig:${pkgs.xorg.libXtst}/lib/pkgconfig:${pkgs.xorg.libXxf86vm}/lib/pkgconfig:${pkgs.xorg.libXaw}/lib/pkgconfig:${pkgs.xorg.libXv}/lib/pkgconfig:${pkgs.xorg.libXvMC}/lib/pkgconfig:${pkgs.xorg.libXres}/lib/pkgconfig:${pkgs.xorg.libXpresent}/lib/pkgconfig:${pkgs.xorg.libXau}/lib/pkgconfig:${pkgs.xorg.libXdmcp}/lib/pkgconfig:${pkgs.libuuid.dev}/lib/pkgconfig:${pkgs.xorg.libxcb}/lib/pkgconfig:${pkgs.xorg.xcbutil}/lib/pkgconfig:${pkgs.xorg.xcbutilimage}/lib/pkgconfig:${pkgs.xorg.xcbutilkeysyms}/lib/pkgconfig:${pkgs.xorg.xcbutilrenderutil}/lib/pkgconfig:${pkgs.xorg.xcbutilwm}/lib/pkgconfig:${pkgs.xorg.xcbutilcursor}/lib/pkgconfig:''${PKG_CONFIG_PATH:-}"

    # Diligent/volk loads libvulkan.so.1 dynamically at runtime, so pkg-config
    # and executable RUNPATH alone are not enough on NixOS.
    dotnet_fxr="$(ls -d "$DOTNET_ROOT"/host/fxr/*/ 2>/dev/null | sort -V | tail -n 1)"
    dotnet_runtime="$(ls -d "$DOTNET_ROOT"/shared/Microsoft.NETCore.App/*/ 2>/dev/null | sort -V | tail -n 1)"
    export LD_LIBRARY_PATH="''${dotnet_fxr%/}:''${dotnet_runtime%/}:${pkgs.vulkan-loader}/lib:${pkgs.libglvnd}/lib:${pkgs.libGL}/lib:${pkgs.mesa}/lib:${pkgs.egl-wayland}/lib:''${LD_LIBRARY_PATH:-}"

    # Install the NixOS Conan hook.  Written to ~/.conan2/extensions/hooks/
    # which Conan 2.x picks up automatically for every build.
    # Remove first: the Nix store source is read-only, so cp would create a
    # read-only destination; subsequent shell entries would fail to overwrite it.
    _HOOKS_DIR="$HOME/.conan2/extensions/hooks"
    mkdir -p "$_HOOKS_DIR"
    rm -f "$_HOOKS_DIR/hook_nixos_fix.py"
    cp "${nixosConanHook}" "$_HOOKS_DIR/hook_nixos_fix.py"
    unset _HOOKS_DIR

    echo "[sagaengine-dev] -- tool versions ----------------------------------"
    echo "[sagaengine-dev]  cmake   : $(cmake   --version 2>/dev/null | head -1 || echo 'NOT FOUND')"
    echo "[sagaengine-dev]  conan   : $(conan   --version 2>/dev/null          || echo 'NOT FOUND')"
    echo "[sagaengine-dev]  ninja   : $(ninja   --version 2>/dev/null          || echo 'NOT FOUND')"
    echo "[sagaengine-dev]  gcc     : $(gcc     --version 2>/dev/null | head -1 || echo 'NOT FOUND')"
    echo "[sagaengine-dev]  g++     : $(g++     --version 2>/dev/null | head -1 || echo 'NOT FOUND')"
    echo "[sagaengine-dev]  dotnet  : $(dotnet  --version 2>/dev/null          || echo 'NOT FOUND')"
    echo "[sagaengine-dev]  sccache : $(sccache --version 2>/dev/null          || echo 'NOT FOUND')"
    echo "[sagaengine-dev] ---------------------------------------------------"

    # Conan 2.x resolves profile names from ~/.conan2/profiles/.
    # Create the default build profile if missing.
    if [ ! -f "$HOME/.conan2/profiles/default" ]; then
      echo "[sagaengine-dev]  conan default profile missing - running 'conan profile detect'"
      conan profile detect
      echo "[sagaengine-dev]  created: $HOME/.conan2/profiles/default"
    else
      echo "[sagaengine-dev]  conan default profile: $HOME/.conan2/profiles/default"
    fi

    # Symlink all project profiles into ~/.conan2/profiles/ so they can be
    # referenced by name (e.g. --profile linux-gcc) without a path prefix.
    mkdir -p "$HOME/.conan2/profiles"
    for _profile in "$PWD/Config/conan/profiles/"*; do
      [ -f "$_profile" ] || continue
      _name=$(basename "$_profile")
      _target="$HOME/.conan2/profiles/$_name"
      if [ ! -e "$_target" ] || [ -L "$_target" ]; then
        ln -sf "$_profile" "$_target"
        echo "[sagaengine-dev]  conan profile linked: $_name -> $_target"
      fi
    done

    echo "[sagaengine-dev] -- ready ------------------------------------------"
  '';
}
