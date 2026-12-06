# Cross-Build And Package (Docker) Reference

Verified procedure for producing the ARM64 Debian package on any host — including
Windows, where a native `aarch64-linux-gnu` toolchain is impractical. This is the
same flow the repository's `Dockerfile.cp0` automates.

## When To Use

- Building the device (ARM64) package from Windows.
- Reproducing a release on a clean machine without installing a cross toolchain.
- Any host where `cmake --preset cp0-cross` fails because `aarch64-linux-gnu-gcc`
  is not installed.

On a native Linux/macOS host that already has the cross toolchain, the plain preset
flow also works:

```sh
cmake --preset cp0-cross
cmake --build --preset cp0-cross-rel
cpack --preset cp0-cross-deb
# or: cmake --workflow --preset cp0-cross-package
```

## Prerequisites

- Docker Desktop installed and **running** (`docker version` must report a server).
  Linux containers are required (`docker version --format '{{.Server.Os}}'` → `linux`).
- Internet access on first run (the toolchain image pulls Debian; the build
  downloads the CM0 BSP and LVGL via `FetchContent`/toolchain, cached under
  `.cache/`).

## Steps

All commands run from the repository root.

1. Confirm the tree state and never clean shared caches first:

   ```sh
   git status
   ```

2. Build (or rebuild) the cross-build image. Layers are cached, so repeat runs
   are fast. Set `APP_USE_TLS` handling and everything else via CMake presets.

   ```powershell
   docker build -f Dockerfile.cp0 -t cp0-cross-builder .
   ```

3. Configure + build + package in one container run. Mount the repo at `/src`.

   ```powershell
   docker run --rm -v "${PWD}:/src" cp0-cross-builder `
     bash -lc "cmake --preset cp0-cross && cmake --build build/cp0-cross --config Release && (cd build/cp0-cross && cpack -C Release)"
   ```

   On bash hosts:

   ```sh
   docker run --rm -v "$PWD:/src" cp0-cross-builder \
     bash -lc "cmake --preset cp0-cross && cmake --build build/cp0-cross --config Release && (cd build/cp0-cross && cpack -C Release)"
   ```

4. The package is written to `dist/`. The filename is
   `<DISPLAY_NAME-no-spaces>_<VERSION>_<REVISION>_<ARCH>.deb` (e.g.
   `AgentPortal_0.2.1_rev1_arm64.deb`).

## Verification

Run inside the same image so `file`/`dpkg-deb` resolve target metadata:

```sh
docker run --rm -v "$PWD:/src" cp0-cross-builder bash -lc "\
  file dist/*.deb; \
  dpkg-deb -f dist/*.deb Package Version Architecture Depends; \
  dpkg-deb -c dist/*.deb | sed 's/.*\///' | sort"
```

Confirm:

- `Architecture: arm64`
- the built executable is `ELF 64-bit ... ARM aarch64` (check
  `build/cp0-cross/Release/<EXE>` with `file`)
- the package installs the executable under `/usr/bin/<EXE>`, the config under
  `/etc/<CONF>.conf`, the APPLaunch `.desktop`, and any optional systemd service
- the packaged `/etc/<CONF>.conf` carries the intended runtime defaults

## Pitfalls Learned

- **Stale identity in the build cache.** `APP_DISPLAY_NAME`, the project name, and
  the package filename are cached in `build/cp0-cross/CMakeCache.txt`. After
  renaming the app, delete `build/cp0-cross` once and reconfigure, or the `.deb`
  keeps the old filename while the binary uses the new one.
- **PowerShell treats git/cmake stderr as failure.** Progress output on stderr
  yields a non-zero `$?` even on success. Check the artifact in `dist/` (or the
  explicit `EXIT=` echo) instead of trusting the shell exit code.
- **CMake must be ≥ 3.31.** The Debian `trixie-slim` image ships 3.31.x; older
  distro images fail at `cmake_minimum_required`.
- **Optional TLS.** Plain `http://`/`ws://` deployments set `APP_USE_TLS=OFF` (in
  the `cp0-native` preset) so the BSP needs no OpenSSL. For `https://`/`wss://`,
  enable `APP_USE_TLS=ON` and ensure the BSP sysroot provides `openssl/ssl.h`
  plus `libssl`/`libcrypto`; otherwise the link step fails.
- **Do not commit artifacts.** `build/`, `dist/`, and `.cache/` are git-ignored.
  Verify nothing binary was staged before committing.

## Deploy To Device

See the repository `BUILD.md`. In short: `scp` the `.deb` to the device, then
`sudo apt install --no-install-recommends ./<package>.deb`. Deployment and store
upload still require explicit user authorization and known credentials.
