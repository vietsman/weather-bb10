# Migration plan: AccuWeather widget API → Open-Meteo

## 1. What the app actually needs

The Weather app never consumes JSON directly. The chain is:

```
libweatherlib.so.1  (curl)  ->  XML  ->  libxml2 SAX  ->  PPS text  ->  QueryResult
libweather.so       ->  PPS -> QVariantMap model.weather -> QML
```

So there are exactly three places a replacement can live:

| Option | Where Open-Meteo JSON is handled | App change | Proxy needed |
|---|---|---|---|
| **A. Protocol translation** (recommended first) | a small server that returns the app's XML dialect | none | yes |
| **B. JSON→PPS adapter inside the app** | new code at the parser boundary in `libweatherlib.so.1` | patch | no |
| **C. Reimplement `libweatherlib.so.1`** | our own library exporting the 17 `weather_*` functions | replace library | no |

The stable contract is the **PPS output** (`currentconditions`, `forecast`,
`hourly`, `citylist`, ...), not the XML. Option A keeps the original parser
(already proven on the device); B and C remove the XML layer.

## 2. Open-Meteo endpoints

Forecast (replaces both `weather-data.asp` forms):

```
https://api.open-meteo.com/v1/forecast
  ?latitude=<lat>&longitude=<lon>
  &current=temperature_2m,relative_humidity_2m,apparent_temperature,is_day,
           precipitation,weather_code,cloud_cover,pressure_msl,
           wind_speed_10m,wind_direction_10m,wind_gusts_10m
  &hourly=temperature_2m,apparent_temperature,precipitation,weather_code,
          wind_speed_10m,relative_humidity_2m,visibility
  &daily=weather_code,temperature_2m_max,temperature_2m_min,sunrise,sunset,
         uv_index_max,precipitation_sum,wind_speed_10m_max,
         wind_direction_10m_dominant
  &timezone=auto&forecast_days=5
```

Geocoding (replaces `city-find.asp`):

```
https://geocoding-api.open-meteo.com/v1/search?name=<text>&count=10&language=en&format=json
```

Optional unit parameters instead of converting ourselves:
`&temperature_unit=fahrenheit&wind_speed_unit=mph` when `metric=0`.

No API key. Free tier is non-commercial with rate limits - cache responses.

## 3. Field mapping (Open-Meteo → app PPS keys)

| App (XML element → PPS) | Open-Meteo source | Notes |
|---|---|---|
| `currentconditions.temperature` | `current.temperature_2m` | round to int |
| `currentconditions.realfeel` | `current.apparent_temperature` | |
| `currentconditions.humidity` | `current.relative_humidity_2m` | |
| `currentconditions.weathertext` / `txtshort` | `weather_code` → WMO text | lookup table |
| `currentconditions.weathericon` | `weather_code` (+ `is_day`) | WMO → icon number 1-44 |
| `currentconditions.windspeed` / `windgusts` | `wind_speed_10m` / `wind_gusts_10m` | mph when imperial |
| `currentconditions.winddirection` | `wind_direction_10m` | degrees → 16-point compass |
| `currentconditions.precip` | `current.precipitation` | |
| `currentconditions.uvindex` / `maxuv` | `daily.uv_index_max[0]` | |
| `currentconditions.sunrise` / `sunset` | `daily.sunrise[0]` / `sunset[0]` | `H:MM` |
| `currentconditions.hightemperature` / `lowtemperature` | `daily.temperature_2m_max/min[0]` | |
| `currentconditions.obsdate`, `forecast.day.obsdate` | `current.time` / `daily.time` | **`M/D/YYYY`** |
| `currentconditions.time`, `hour.time` | ISO time | **`H:MM`** |
| `currentconditions.url` | any link | becomes `links.current`; app appends `&metric=` |
| `forecast.day.daytime/nighttime` | `daily.*` + hourly day/night split | icons day vs night |
| `hourly.hour` | `hourly.*` (24 entries) | time/icon/temp/realfeel/precip/txtshort |
| `local.city/adminArea/country/code/cityId/lat/lon` | geocoding result | `cityId` is round-tripped as `cityId:<lat>,<lon>` |
| `local.currentGmtOffset` | `utc_offset_seconds / 3600` | **hours**, not minutes |
| `citylist.us/intl/location` | geocoding results | US under `us`, rest under `intl` |

Verified parser quirks to honour: dates `M/D/YYYY`; times `H:MM`; offset in
hours; the daily model keeps only the last five `<day>` entries (emit five).

## 4. Option A - protocol translation (already implemented, recommended)

`mock/weather_server.py` + `patch_weatherlib.py`:

1. Patch the three host literals in a copy of `libweatherlib.so.1`
   (`rimbb10.accu-weather.com` → proxy host:port). Path and `%` formats stay.
2. Proxy parses `location`, `latitude/longitude`, `langid`, `metric`; calls
   Open-Meteo; renders the XML dialect; serves placeholder/empty `images`.
3. Install the patched library in the app's `native/lib/` (shadows the system
   copy through `LD_LIBRARY_PATH`).
4. Log every request and compare the app's `cache.json` with expected values.

Done and verified on the device: request paths, parse success, cache values.
Remaining hardening: city-find through the UI, alerts section, icon polish,
offline fallback, running the proxy on-device instead of the Mac.

## 5. Option B - JSON→PPS adapter inside the app

Patch point: `sub_2620` in `libweatherlib.so.1` currently does
`xmlSAXUserParseMemory(...)` and then encodes PPS. Plan:

1. Keep the URL builder (`sub_406c`, `sub_43a8`) but point the literals at
   `https://api.open-meteo.com/...` (same-length or shorter host; add TLS
   options to `sub_4b30`: `CURLOPT_SSL_VERIFYPEER/HOST`, CA bundle path).
2. Replace the SAX callback registration with a JSON parser (vendor a small
   C parser such as cJSON/jsmn into the library, or reuse QtScript via the
   Cascades side) that reads the Open-Meteo document.
3. Emit the same PPS keys the SAX callbacks emit today (table in
   `docs/server-surface-inventory.md`), so `libweather.so` and the QML stay
   untouched.
4. Keep `QueryResult` semantics: `[1]` status, `[2]` error, `[3]` PPS string,
   `[4]` HTTP status.
5. Tests: run against recorded Open-Meteo JSON, diff the PPS output with the
   PPS produced by the XML path from the same data.

Effort is moderate but higher risk: hand-written JSON→PPS code inside a
proprietary ARM library, and the parser is only reachable through the app.

## 6. Option C - reimplement `libweatherlib.so.1`

Write a replacement `.so` exporting the 17 `weather_*` functions, implement:

- synchronous + asynchronous requests, cancellation (`weather_cancel`),
- current/location/coordinates × forecast/conditions (same endpoint, the
  distinction is which sections the caller reads),
- proxy credential hook (or a no-op),
- Open-Meteo HTTPS via libcurl (or the bb10-cxx20 toolchain with a modern TLS
  stack), geocoding, PPS encoding of `QueryResult`.

Pros: no XML, no patched proprietary code, easy to extend. Cons: largest
surface, must match threading/callback semantics exactly; only the app can
validate it.

## 7. Suggested sequence

1. **A (done)** - proves the data mapping and the UI path with zero risk.
2. **A+** - add all XML sections, test city search in the UI, move the proxy
   on-device (small native HTTP server) for a standalone demo.
3. **B or C** - only if the goal is no proxy. Prefer C if long-term
   maintainability matters, B if minimal change matters.

## 8. Validation checklist

- `mock/requests.log` shows the expected paths/params.
- App log has no `JSON Decode Error` / `Service Error`.
- `cache.json` has correct current conditions, 5 daily entries with today's
  date, 24 hourly entries.
- Toggle units (metric/imperial) and check a second request.
- Search and add a city (city-find path), then forecast by `cityId`.
- Icon/text spot checks against WMO codes.
