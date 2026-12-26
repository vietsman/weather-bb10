# Installing the Weather revival

This installs our Open-Meteo `libweatherlib.so.1` and the Open-Meteo branding
into the stock BlackBerry 10 Weather app (`sys.weather`).

## Requirements

- BlackBerry 10 phone with the stock Weather app (tested on a Classic running
  OS 10.3.3; other 10.3.x devices use the same app).
- SSH access to the phone as **root**. Developer Mode alone gives the `dev`
  user, which cannot write to `/apps`; the device must be rooted.
- Internet access on the phone (Wi-Fi or mobile data).
- A computer with `ssh`, `scp` and `python3` (Linux, macOS, or WSL/Git Bash on
  Windows).

## Install

The release ships a single zip (`weather-bb10-<version>.zip`) that installs
either way: as an AutoRoot v4 addon package on the phone, or as a
computer-side SSH bundle.

### On the phone (AutoRoot v4 addon)

1. Copy `weather-bb10-<version>.zip` to the phone (e.g. `/tmp` over SSH).
2. Run:

   ```sh
   /var/rootdata/installer /tmp/weather-bb10-<version>.zip
   ```

3. Launch Weather on the phone. The addon is idempotent: the boot loader
   re-applies it cleanly after OS updates restore the stock files.

### From a computer (SSH)

1. Download and extract the zip.
2. Run, replacing the address with your phone's:

   ```sh
   ./install.sh root@<phone-ip>
   ```

   A non-standard SSH port can be passed via the environment:

   ```sh
   SSH_OPTS="-p 2222" ./install.sh root@<phone-ip>
   ```

3. Launch Weather on the phone.

The script is safe to re-run. It reports whether the QML files were patched,
already patched, or left untouched because the stock text did not match.

## What it changes

Everything is under the app's own directory
(`/apps/sys.weather.gYABgKOf0EhVEWtCxrbBQ00sPSg/`):

| File | Change |
|---|---|
| `native/lib/libweatherlib.so.1` | Our replacement library, installed with owner `apps:10098` and mode `755`. The app's `LD_LIBRARY_PATH` loads it instead of the system copy. |
| `native/assets/Components/LocationDropDown.qml` | AccuWeather logo image replaced by an `Open-Meteo.com` label. Owner `apps:10098`, mode `640`. |
| `native/assets/Components/WeatherProviderLink.qml` | Footer logo replaced by `Open-Meteo.com` text; accessibility label updated. Owner `apps:10098`, mode `640`. |

It also deletes `cache.json` from the app's data directory
(`/accounts/1000/appdata/sys.weather.gYABgKOf0EhVEWtCxrbBQ00sPSg/data/`) so the
next request fetches fresh data, and stops a running Weather process. Saved
locations in `settings.json` are left alone.

There is no backup or uninstaller: the stock app relies on a dead web service,
and this installer overwrites the files above in place. The only library file
it adds can be removed with:

```sh
ssh root@<phone-ip> 'rm /apps/sys.weather.gYABgKOf0EhVEWtCxrbBQ00sPSg/native/lib/libweatherlib.so.1'
```

(That reverts the data source to the dead service; the QML edits remain.)

`libweather.so` and the rest of the app package are never modified.

## Notes and limitations

- Weather data comes from Open-Meteo. "More at Open-Meteo.com" opens
  <https://open-meteo.com/>; Radar Maps and Extended Forecast open Windy pages
  for the location.
- Alerts are fetched from NWS (US), ECCC (Canada) and MeteoAlarm (Europe).
  Locations without an active alert have the Weather Alerts menu item disabled,
  as in the stock app.
- Current location uses the OS location manager with the stock 30-second wait,
  then falls back to BigDataCloud IP-based location when no GPS fix is available.
- The QML branding substitutions match the stock 10.3.3 text. If an OS update
  restores different files, re-run the installer; the library part still works
  even if the branding patterns are not found.

## Build from source

```sh
./build.sh
```

This requires Docker and pulls `yamsergey/bb10-ndk:0.6` (BlackBerry 10 Native
SDK 10.3.1). It writes `replacement/libweatherlib.so.1`. The release zip can
be built locally with:

```sh
./pack-addon.sh <version>
```
