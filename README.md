# cOrange

C implementation of an OrangeHRM API client with an SDL2 desktop UI for attendance punch in/out.

## Features

* **OAuth2 (password grant)**: Obtain access token using username, password, client_id, and client_secret.
* **REST API**: GET, POST, PUT, PATCH, DELETE with Bearer token.
* **Attendance punch**: Submit punch in/out records to OrangeHRM.
* **SDL2 UI**:
  * **Main screen**: Elapsed timer, current date/time, Start, Stop, and Configuration button.
  * **Configuration screen**: Edit base URL, employee ID, username, password, client ID, and client secret; Save (encrypted) or Close.
* **Secure config**: Password and client secret are stored encrypted in `config.json`.

## Requirements

* C compiler (GCC or Clang), C11
* [libcurl](https://curl.se/libcurl/)
* [json-c](https://github.com/json-c/json-c)
* [SDL2](https://www.libsdl.org/) and [SDL2_ttf](https://github.com/libsdl-org/SDL_ttf)
* (Optional) [SDL2_image](https://github.com/libsdl-org/SDL_image) for the window icon (`assets/icon.png`)
* A TrueType font (e.g. DejaVu or Liberation) for the UI

### Installing dependencies (Linux)

**Ubuntu / Debian:**

```bash
sudo apt update
sudo apt install build-essential libcurl4-openssl-dev libjson-c-dev libsdl2-dev libsdl2-ttf-dev
# Optional, for window icon:
# sudo apt install libsdl2-image-dev
sudo apt install fonts-dejavu-core   # or fonts-liberation
```

**Fedora:**

```bash
sudo dnf install gcc json-c-devel libcurl-devel SDL2-devel SDL2_ttf-devel dejavu-sans-fonts
```

## Build

```bash
mkdir build
cd build
cmake ..
make
```

Executable: `build/corange`.

## Configuration

The app reads and writes `config.json` in the current working directory. You can create it manually or use the in-app **Conf** button to open the Configuration UI and save settings.

### Config file structure

| Field         | Description                                      |
|---------------|--------------------------------------------------|
| `base_url`    | OrangeHRM base URL (e.g. `https://test.orangehrm.com`) |
| `username`    | Your OrangeHRM username                          |
| `password`    | Your password (stored encrypted in file)         |
| `employee_id` | Employee ID used as `empNumber` for attendance   |
| `client_id`   | OAuth2 client ID                                 |
| `client_secret` | OAuth2 client secret (stored encrypted in file) |
| `type`        | Grant type; use `"password"` for this app       |

Example (before encryption; the app will encrypt `password` and `client_secret` when you save):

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

You can copy `config.json.template` to `config.json` and fill in your values, or enter everything in the Configuration UI and click **Save**.

## Usage

1. **Run the app** (from project root or from `build/` if `config.json` is there):

   ```bash
   ./build/corange
   ```

2. **First run**: If `config.json` is missing or invalid, open **Conf**, enter base URL, username, password, employee ID, client ID, and client secret, then click **Save**.

3. **Punch in**: Click **Start**. The elapsed time is shown.

4. **Punch out**: Click **Stop**. The app submits the attendance record to OrangeHRM in the background.

5. **Change settings**: Click **Conf**, edit fields, then **Save** or **Close**. **Close** discards changes.

## License

This project is licensed under the MIT License — see the [LICENSE](LICENSE) file for details.
