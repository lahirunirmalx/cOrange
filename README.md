# cOrange

C/C++ implementation of an OrangeHRM API client with an LVGL desktop UI for attendance punch in/out. The UI is built on [smooth_ui_toolkit](https://github.com/lahirunirmalx/smooth_ui_toolkit) (LVGL C++ wrapper + spring-animated NumberFlow widgets) and renders through LVGL's built-in SDL2 driver.

## Features

* **OAuth2 (password grant)**: Obtain access token using username, password, client_id, and client_secret.
* **REST API**: GET, POST, PUT, PATCH, DELETE with Bearer token.
* **Attendance punch**: Submit punch in/out records to OrangeHRM.
* **LVGL UI**:
  * **Main screen** (280×170): NumberFlow elapsed timer (`HH:MM:SS`, spring-animated digit transitions), current local date/time, and Start / Stop / Conf buttons.
  * **Configuration screen** (440×260): Edit base URL, employee ID, username, password, client ID, and client secret. Show/Hide toggles on password and secret fields. Save (encrypted) or Close.
  * Window resizes between the two screens; Esc returns from config to main.
* **Secure config**: Password and client secret are stored encrypted in `config.json`.

## Requirements

* C++17 toolchain (GCC ≥ 8 or Clang ≥ 7)
* CMake ≥ 3.14, network access on first configure (FetchContent pulls LVGL and smooth_ui_toolkit)
* [libcurl](https://curl.se/libcurl/)
* [json-c](https://github.com/json-c/json-c)
* [SDL2](https://www.libsdl.org/) (LVGL's desktop display driver uses SDL2 underneath)

LVGL v9.4.0 and smooth_ui_toolkit are fetched automatically by CMake — you do **not** install them manually.

### Installing system dependencies (Linux)

**Ubuntu / Debian:**

```bash
sudo apt update
sudo apt install build-essential cmake libcurl4-openssl-dev libjson-c-dev libsdl2-dev
```

**Fedora:**

```bash
sudo dnf install gcc gcc-c++ cmake json-c-devel libcurl-devel SDL2-devel
```

## Build

```bash
cmake -S . -B build
cmake --build build -j$(nproc)
```

First configure downloads:

* [`lvgl/lvgl@v9.4.0`](https://github.com/lvgl/lvgl) — UI framework with the SDL display backend
* [`lahirunirmalx/smooth_ui_toolkit`](https://github.com/lahirunirmalx/smooth_ui_toolkit) — animation utilities + NumberFlow

Subsequent builds are incremental.

Executable: `build/corange`.

## Configuration

The app reads and writes `config.json` in the current working directory. Create it manually or use the in-app **Conf** button.

### Config file structure

| Field           | Description                                            |
|-----------------|--------------------------------------------------------|
| `base_url`      | OrangeHRM base URL (e.g. `https://test.orangehrm.com`) |
| `username`      | OrangeHRM username                                     |
| `password`      | Password (stored encrypted in file)                    |
| `employee_id`   | Employee ID used as `empNumber` for attendance         |
| `client_id`     | OAuth2 client ID                                       |
| `client_secret` | OAuth2 client secret (stored encrypted in file)        |
| `type`          | Grant type; always `"password"` for this app           |

Example (plaintext; the app encrypts `password` and `client_secret` on save):

```json
{
    "base_url": "https://test.orangehrm.com",
    "username": "your_username",
    "password": "your_password",
    "employee_id": "1",
    "client_id": "test_client",
    "client_secret": "your_client_secret",
    "type": "password"
}
```

Copy `config.json.template` to `config.json` and fill in your values, or enter everything in the Configuration UI and click **Save**.

## Usage

1. **Run the app** from the project root (so `config.json` is found):

   ```bash
   ./build/corange
   ```

2. **First run**: If `config.json` is missing or invalid, click **Conf**, fill in the fields, click **Save**.

3. **Punch in**: Click **Start**. The NumberFlow timer begins counting up.

4. **Punch out**: Click **Stop**. The app submits the attendance record to OrangeHRM on a background thread.

5. **Edit settings**: Click **Conf**. **Save** persists changes; **Close** (or **Esc**) discards them.

## Project layout

```text
main.cpp               # LVGL UI + main loop
orangehrm_client.{c,h} # OAuth2 + REST client (libcurl + json-c)
lv_conf.h              # LVGL build configuration (SDL backend, fonts, FULL render mode)
CMakeLists.txt         # FetchContent pulls LVGL + smooth_ui_toolkit
config.json.template   # Starter config
```

## License

MIT — see [LICENSE](LICENSE).
