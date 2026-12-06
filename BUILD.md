# CardputerZero App — Build & Deploy Guide

A simple, repeatable recipe to build an ARM64 Debian package from a CardputerZero
template project and install it on a device. Works for any app derived from this
template — substitute your own names where placeholders appear.

---

## Placeholders used in this guide

Replace these in the commands below with your project's values:

| Placeholder | Meaning | Where to find it |
| --- | --- | --- |
| `<PROJECT_DIR>` | Repo folder, e.g. `C:\dev\MyApp` | your checkout |
| `<EXE>` | Executable / CMake project name | `project(<EXE> ...)` in `CMakeLists.txt` |
| `<DISPLAY_NAME>` | Human name shown in the launcher | `APP_DISPLAY_NAME` in `cmake/cm0-package.cmake` |
| `<CONF>` | Config file/dir identity | `config/<CONF>.conf` |
| `<PKG>` | Built package filename | `dist/<DISPLAY_NAME-no-spaces>_<ver>_rev1_arm64.deb` |
| `<user>` / `<device-ip>` | Login + address of the CardputerZero | your device |

> The display name and executable name are usually different (e.g. display
> `My App`, executable `my_app`). Spaces in the display name are removed for the
> package filename.

---

## What you get

Building produces one file in `dist/`:

```
dist/<DISPLAY_NAME>_<VERSION>_rev1_arm64.deb
```

An ARM64 Debian package that installs:
- the executable under `/usr/bin/<EXE>`
- the default config under `/etc/<CONF>.conf`
- an **APPLaunch** entry so the app appears in the launcher
- optional systemd service

---

## One-time setup (on your PC)

Do this once per machine.

1. **Install Docker Desktop** and make sure it is **running** (no "paused" state).

2. **Open a terminal in the project folder:**

   ```powershell
   cd <PROJECT_DIR>
   ```

3. **Build the cross-build image** (Debian + ARM64 compiler; cached after first time):

   ```powershell
   docker build -f Dockerfile.cp0 -t cp0-cross-builder .
   ```

---

## Configure the app (optional)

Runtime settings live in `config/<CONF>.conf`. Edit before building when defaults
need to change — for example a backend URL, feature flags, or startup theme:

```ini
[application]
dark_mode=no

# example app-specific section
[agent]
base_url=http://<host>:<port>
```

Commit or stage changes so they are baked into the package.

---

## Build the package (every time)

Run this single command from the project folder:

```powershell
docker run --rm -v "${PWD}:/src" cp0-cross-builder `
  bash -lc "cmake --preset cp0-cross && cmake --build build/cp0-cross --config Release && (cd build/cp0-cross && cpack -C Release)"
```

When it finishes you will see:

```
CPack: - package: /src/dist/<DISPLAY_NAME>_<VERSION>_rev1_arm64.deb generated.
```

The file is now in `dist/`.

> Tip: If you changed the display name or package identity, delete the build cache
> once (`rmdir /s /q build\cp0-cross` on Windows) so the new name is picked up.

---

## Deploy to the device

### Option A — copy and install manually (recommended)

From your PC:

```powershell
scp dist\<PKG>.deb <user>@<device-ip>:~/
```

On the device (SSH in or use its terminal):

```bash
ssh <user>@<device-ip>
sudo apt install --no-install-recommends ~/<PKG>.deb
```

### Option B — included `deploy.sh` (Linux/macOS/WSL only)

```bash
REMOTE_USER=<user> REMOTE_HOST=<device-ip> ./deploy.sh
```

---

## Launch it

After install, open **APPLaunch** on the device and tap the app by its display name.

---

## Troubleshooting

| Symptom | Fix |
| --- | --- |
| `docker: command not found` | Start Docker Desktop, reopen the terminal. |
| `Cannot connect to the Docker daemon` | Wait until Docker Desktop finishes starting. |
| Build fails downloading BSP/LVGL | Needs internet the first time; re-run the command. |
| Runtime/app-specific failure | Check the app's config file and network reachability. |
| App not in launcher | Reinstall the `.deb`; confirm `apt install` finished cleanly. |
| Wrong/old package name | Delete `build\cp0-cross` once, then rebuild. |

---

## Where things land (quick map)

Paths follow `<EXE>`, `<CONF>`, and `<DISPLAY_NAME>` from your project:

| Path (on device) | Purpose |
| --- | --- |
| `/usr/bin/<EXE>` | Executable |
| `/etc/<CONF>.conf` | System config |
| `~/.config/<CONF>/<CONF>.conf` | Per-user config override (if the app writes one) |
| `/usr/share/APPLaunch/applications/<EXE>.desktop` | Launcher entry |
| `/usr/share/<EXE>/` | Fonts, images, audio and other assets |
| `/usr/lib/systemd/system/<EXE>.service` | Optional systemd service |

---

## Before publishing to the App Store (optional)

Store upload validation rejects unedited template metadata. Check and update:

- `cmake/cm0-package.cmake` → `APP_MAINTAINER` (your name + email)
- `app-builder.json` → the `store` section (`summary`, `description`,
  `categories`, `license`, `author`, `share_code`, icon, screenshots)
- `app-builder.json` → `permissions` must match shipped behavior

Validate the manifest before upload:

```shell
cmake -P .agents/skills/cardputerzero-package-release/scripts/validate_app_builder.cmake
```
