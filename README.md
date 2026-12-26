# weather-bb10

<img src="screenshots/current-tab-dec25.png" alt="Stock BB10 Weather app, Current tab, fed by Open-Meteo" width="360">

**The stock BlackBerry 10 Weather app lives again.** It has been dead weight for
years: it pulls data from AccuWeather's old widget service
(`rimbb10.accu-weather.com`), that service is gone, and the app just shows stale
or missing weather. The app itself is fine — only its backend died. So I did what
the community does best: I replaced the backend.

This project is a clean-room replacement of the app's network library
(`libweatherlib.so.1`) that talks to [Open-Meteo](https://open-meteo.com)
instead, plus a couple of small UI edits to credit the new provider. The stock
app's UI, gestures and animations are untouched — it's the Weather app you
already know, just actually working.

## What you get

- **Current conditions, hourly and 5-day forecast** through the stock UI.
- **Location search and saved locations** work as they always did.
- **Severe weather alerts** — NWS (US), ECCC (Canada) and MeteoAlarm (Europe) —
  surfaced through the app's existing alert bar and menu entry.
- **IP-based location fallback**: if the GPS fix doesn't come within the stock
  30-second window, the app falls back to BigDataCloud IP location instead of
  giving up.
- **Open-Meteo branding** in the app footer and location picker (the data
  deserves the credit).
- No API key, no account, no subscription — Open-Meteo is free for this kind of
  use.

## How it works

The app's own directory (`/apps/sys.weather.<id>/`) gets two small changes:

1. `native/lib/libweatherlib.so.1` — our replacement library, which speaks the
   same internal contract the stock `libweather.so` expects, but queries
   Open-Meteo over HTTPS.
2. Two QML files (`LocationDropDown.qml`, `WeatherProviderLink.qml`) with the
   AccuWeather logo swapped for an "Open-Meteo.com" credit.

Everything else — the app binary, the rest of the package, your saved locations
— is left alone. The installer also clears the 15-minute weather cache so the
first launch fetches fresh data. The patch is idempotent: it re-applies cleanly
at every boot and after OS updates restore the stock files.

The install package is an AutoRoot v4 addon (the same mechanism the community
VoLTE addon uses), but the addon directory is only the delivery vehicle — the
patched files land in the stock app's own `native/` directories, exactly where
they belong.

## Requirements — both are mandatory

1. **A rooted BlackBerry 10 device.** Root for BB10 is the work of
   **Oleksandr** — see [bb10.root.sx](https://bb10.root.sx/). Root is required
   because the Weather app lives in `/apps`, which is read-only otherwise, and
   the installer needs root to stop the running app and fix file ownership.
2. **The Trellis network patch** by **JBraddockm** —
   [github.com/JBraddockm/trellis](https://github.com/JBraddockm/trellis).
   Trellis adds system-wide TLS 1.3 support to BB10. Open-Meteo's HTTPS
   endpoints require modern TLS that the stock BB10 network stack cannot
   negotiate, so without Trellis installed the app cannot fetch data at all.
   (Trellis also restores OAuth2 for Gmail/Outlook and is currently in its
   testing phase — feedback to JBraddockm is welcome.)

If either of these is missing, don't bother installing this — it won't work.

## Install

1. Root your device (see [bb10.root.sx](https://bb10.root.sx/)) and install
   [Trellis](https://github.com/JBraddockm/trellis/releases/tag/latest).
2. Download `weather-bb10-addon-v1.1.0.zip` from the
   [v1.1.0 release](https://github.com/vietsman/weather-bb10/releases/tag/v1.1.0).
3. Copy the zip to the phone (e.g. `/tmp` over SSH).
4. On the phone, run:

   ```sh
   /var/rootdata/installer /tmp/weather-bb10-addon-v1.1.0.zip
   ```

5. Open Weather. First launch may take a few seconds while it fetches.

Prefer SSH? There's also a plain installer bundle (`weather-bb10-v1.1.0.zip`)
in the same release: `./install.sh root@<phone-ip>`. See
[`INSTALL.md`](INSTALL.md) for requirements and details.

Developed and verified on a BlackBerry Classic running OS 10.3.3; every 10.3.x
device ships the same stock Weather app, so it should work across the line.
Reports from other devices (Q10, Q5, Z10, Z30, Passport, Leap…) are very
welcome, especially if something breaks.

## Screenshots

On-device captures from a BlackBerry Classic, running the stock Weather app
with the Open-Meteo backend:

**Current tab — today (Fri Dec 25):**

<img src="screenshots/current-tab-dec25.png" alt="Current tab, Friday December 25, clear and -6°C" width="360">

**Current tab — the following day (Sun Dec 27), day/night split:**

<img src="screenshots/current-tab-dec27.png" alt="Current tab, Sunday December 27, day and night forecast" width="360">

**Hourly tab:**

<img src="screenshots/hourly-tab.png" alt="Hourly tab, evening hours with clear skies" width="360">

**Location search (Open-Meteo geocoding):**

<img src="screenshots/location-search.png" alt="Location search with geocoding results" width="360">

## Credits

- **This project:** [github.com/vietsman/weather-bb10](https://github.com/vietsman/weather-bb10) —
  clean-room code and reverse-engineering notes only; no BlackBerry binaries
  are redistributed, you patch your own phone's stock app.
- **Root:** Oleksandr — [bb10.root.sx](https://bb10.root.sx/)
- **TLS 1.3 / network patch:** JBraddockm — [Trellis](https://github.com/JBraddockm/trellis)
- **Weather data:** [Open-Meteo](https://open-meteo.com) — free API, no key
  required. BigDataCloud provides the IP-location fallback.

Stand on the shoulders of giants: without Oleksandr's root and JBraddockm's
Trellis this project simply wouldn't exist. Huge thanks to both, and to the
whole BB10 preservation community keeping these devices alive.

Questions and bug reports: open an issue on the repo.

---

# Technical appendix

Everything below is for the curious / for rebuilding from source. Most users
only need the install steps above.

## What is (and is not) in this repo

Included: our own source code, documentation, mock server, sample responses and
helper tools.

**Not included:** BlackBerry's binaries or assets (`libweather.so`,
`libweatherlib.so.1`, QML, images, `bar-descriptor.xml`) and any data pulled
from a device. They are proprietary and must be obtained from your own phone.
The documentation describes their format for interoperability only.

## Layout

| Path | Contents |
|---|---|
| `replacement/weatherlib.c` | our `libweatherlib.so.1`: exports the 17 `weather_*` functions, queries Open-Meteo over HTTPS, builds the JSON `QueryResult` the app consumes |
| `build.sh` | builds `replacement/libweatherlib.so.1` in the BB10 NDK Docker image |
| `install.sh` | installs the library and QML branding on a rooted phone over SSH |
| `INSTALL.md` | install requirements, files changed, notes and limitations |
| `addon/` + `pack-addon.sh` | the AutoRoot v4 addon package and its packer (used by the release workflow) |
| `.github/workflows/release.yml` | builds and publishes a release bundle on `v*` tags |
| `patch_weatherlib.py` | alternative approach: patches the three URL literals of the original library so it talks to `mock/weather_server.py` |
| `mock/weather_server.py` | mock of the old AccuWeather XML dialect, filled from Open-Meteo (forecast + geocoding) |
| `mock/samples/` | sample XML responses generated by the mock |
| `docs/server-surface-inventory.md` | every endpoint, transport option, XML element and callback recovered from the binaries |
| `docs/replacement-library.md` | the recovered JSON contract and how the replacement implements it |
| `docs/phase-a-static-study.md` | function map of `libweather.so` (exidx + disassembly) |
| `docs/open-meteo-migration-plan.md` | migration options and field mapping |
| `tools/elfstudy.py` | local ELF/exidx/disassembly study tool |
| `tools/bbshot.c` | minimal BB10 screen capture (libscreen) |
| `tools/cap.sh` | capture helper over SSH |
| `harness/` | on-device test harnesses used to recover the ABI |

## Build the replacement library

Requires Docker and the BlackBerry 10 Native SDK 10.3.1 (`qcc`, GCC 4.6.3) in
the `yamsergey/bb10-ndk:0.6` image:

```sh
./build.sh
```

This writes `replacement/libweatherlib.so.1`.

## Install on a rooted device (SSH method)

Download a release bundle (or build one) and run the installer; it copies the
library into the app's `native/lib/` and applies the QML branding edits in
place. See [`INSTALL.md`](INSTALL.md) for requirements and details.

```sh
./install.sh root@<phone-ip>
```

The stock app's descriptor sets `LD_LIBRARY_PATH=app/native/lib:/usr/lib/qt4/lib`,
so the installed library shadows the system `libweatherlib.so.1`. `libweather.so`
and the rest of the package are untouched. The app caches weather for 15 minutes
(`data/cache.json`); the installer deletes it to force a refresh.

## What was recovered

- Exactly three HTTP endpoints in the stock app, all served by one libcurl helper.
- `QueryResult` is five words: `[0]` ticket, `[1]` status, `[2]` error code,
  `[3]` JSON text, `[4]` HTTP status.
- The payload is JSON with `locationInfo`, `currentConditions`, `daily`,
  `hourly`, `links` and, for search, `locationList`/`locationCount`.
- `observationTime` is a numeric epoch; `hourly[].time` is a numeric epoch;
  `currentGmtOffset` is in hours; only the last five `daily` entries survive.
- The stock location wait is 30 s (10 s `select` × 3 attempts).

See `docs/` for the details.

## Status

Developed and verified against the stock Weather app on a BlackBerry Classic
(10.3.3). Current location uses the OS location manager (30 s, as in stock) and
falls back to BigDataCloud IP-based location when no GPS fix is available.
Weather alerts are pulled from NWS (US), ECCC (Canada) and MeteoAlarm (Europe)
and shown through the app's existing alert bar and menu action.