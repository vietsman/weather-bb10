# Server-side surface inventory (stock Weather app)

Complete inventory of everything in the Weather app that talks to, or is fed by,
a server. Recovered with REA 7.2.0 / Hopper from:

| Artifact | SHA-256 |
|---|---|
| `libweather.so` (UI, model, locations, proxy) | `30817e3a5ef1f5840aa54a06957a75facb4e209d14f16ffa9944046acb1dcb62` |
| `libweatherlib.so.1` (HTTP + XML, 17 exported `weather_*` functions) | `156d52b4468819fede2c2e22fea82c6982916da5a255f40ee1b8a656c826ad2f` |

## 1. Remote endpoints

There are exactly **three** URL literals in the whole Weather app. All are plain
HTTP GET, all live in `libweatherlib.so.1`, and all go through one curl helper.

| # | URL (format string) | Built in | Purpose |
|---|---|---|---|
| 1 | `http://rimbb10.accu-weather.com/widget/rimbb10/weather-data.asp?latitude=%.2f&longitude=%.2f&langid=%d&metric=%d` | `sub_406c` | forecast/conditions by coordinates (GPS/LBS) |
| 2 | `http://rimbb10.accu-weather.com/widget/rimbb10/weather-data.asp?location=%s&langid=%d&metric=%d` | `sub_406c` | forecast/conditions by stored location id |
| 3 | `http://rimbb10.accu-weather.com/widget/rimbb10/city-find.asp?location=%s&langid=%d` | `sub_43a8` | location search |

Parameters:

- `langid` – numeric language id from the device locale (`confstr(_CS_LOCALE)`; English fallback).
- `metric` – unit setting (0 imperial, 1 metric).
- `location` – the stored location id. The app stores ids such as
  `cityId:43.4643,-80.5204` (observed on the wire) and URL-encodes them.
- `latitude`/`longitude` – `%.2f` coordinates.

`sub_43a8` issues the city-find request twice: once for the current locale and,
when the locale's language is not English, a second request ("city-find2") that
is parsed again. Both use endpoint 3.

## 2. Transport

Single helper `sub_4b30` is the only caller of `curl_easy_setopt` in the app.
Options recovered from its assembly:

| curl option | Value |
|---|---|
| `CURLOPT_URL` (10002) | the URL built by `sub_406c` / `sub_43a8` |
| `CURLOPT_WRITEFUNCTION` (20011) | `sub_4990` (body collector) |
| `CURLOPT_WRITEDATA` (10001) | response struct on the stack |
| `CURLOPT_CONNECTTIMEOUT` (78) | 10 s |
| (`CURLOPT_PROXYUSERPWD` (10006), `CURLOPT_PROXYAUTH` (111)) | only when `ProxyHandler` delivered credentials |

- No `CURLOPT_USERAGENT`: requests carry no User-Agent (confirmed by the mock's
  request log, `UA=None`).
- No TLS options: the API is HTTP only.
- Only HTTP 200 with a non-empty body is accepted. Status is returned in
  `QueryResult.httpStatus`; an empty body or transport error becomes a service
  error (`sub_4b30` sets error 2 for HTTP status, 3 for empty body, 10 when
  `curl_easy_init` fails; `6` = DNS failure is special-cased).
- Proxy: `ProxyHandler` in `libweather.so` talks to the `proxyserver` PPS object
  (`getproxy`, `httpproxylogin`), shows `ProxyCredentialsDialog` if needed, and
  calls the exported `weather_set_http_proxy_credentials`.

## 3. Response handling

`sub_2620` parses the XML body with libxml2 SAX
(`xmlSAXUserParseMemory`) using SAX2 callbacks:

| Callback | Address |
|---|---|
| `startElementNs` | `sub_314c` |
| `endElementNs` | `sub_2910` |
| `characters` | `sub_4930` |

The callbacks write a PPS text buffer (`pps_encoder_*`) that becomes
`QueryResult.data`. `libweather.so`'s `ServiceManager::onWeatherDataReady`
(`sub_12670`) maps the PPS keys to the camelCase `model.weather` keys the QML
reads (`currentConditions`, `daily`, `hourly`, `links`, `alerts`, ...).

### XML dialect (AccuWeather widget schema)

Root containers and their fields (pointer table at `0x8310` in
`libweatherlib.so.1`):

- `currentconditions` – temperature, realfeel, humidity, weathertext,
  weathericon, windgusts, windspeed, winddirection, precip, uvindex, index,
  windchill, obsdate, sunrise, sunset, url, txtshort, txtlong, hightemperature,
  lowtemperature, maxuv, time
- `forecast` / `day` – number, obsdate, sunrise, sunset, `daytime`, `nighttime`
  (each: txtshort, txtlong, weathericon, hightemperature, lowtemperature,
  windspeed, winddirection, maxuv)
- `hourly` / `hour` – time, weathericon, temperature, realfeel, precip, txtshort
- `citylist` / `us` | `intl` / `location` – city, adminArea, country,
  countryCode, cityId, code
- `local` – city, adminArea, country, code, cityId, postalCode, lat, lon,
  currentGmtOffset
- `images`, `mobileLink`, `failure`, `watchwarnareas`, `warningtype`,
  `daylight`, `units`

Parsing details (code-confirmed): `obsdate` is `M/D/YYYY` (tokenized on `/`,
`timegm`); `sunrise`/`sunset`/`time` are `H:MM` with optional AM/PM
(`sub_2828`); `currentGmtOffset` is in hours; the daily model keeps the last
five `<day>` entries (10 days → days 5-9, verified on device).

## 4. Server-controlled data that reaches other apps

The server XML can carry URLs. They do not cause background downloads; they
become the `links` map the user can tap (`HttpLinkActionItem`):

- `currentconditions.url` → `links.current` (verified in `cache.json`:
  `appworld://apps&metric=1`; the client appends `&metric=<n>`).
- `forecast`/`day` url, `images` url and `mobileLink` fill the remaining link
  slots (`maps`, `alerts`, `tenday` are read by `CityPage.qml`).
- `watchwarnareas`/`warningtype` feed `model.weather.alerts` (headline shown by
  `AlertBar.qml`).

## 5. Non-remote interfaces used by the app

- PPS: `/pps/services/geolocation/status` (location services state),
  `/pps/services/locale/uom` (units), `/pps/system/settings`.
- `proxyserver` PPS for proxy discovery/credentials.
- Invoke targets: its own `sys.weather.app`; outgoing `settings://wifi`,
  `settings://radio`, `settings://location`, `settings://permissions`
  (`bb.action.OPEN`), `appworld://` links from server XML, and
  `bb.action.SHARE` for sharing weather text.
- QML module `sys.weather 1.0` (C++ types registered by `libweather.so`).

## 6. Exported API of `libweatherlib.so.1`

All 17 `weather_*` exports (address in parentheses) – sync/async pairs for
search, forecast and conditions, by current location, stored location or
coordinates:

`weather_init` (0x58c9), `weather_location_search` (0x59a9),
`weather_location_search_async` (0x59f9),
`weather_current_location_forecast` (0x5a5d),
`weather_current_location_forecast_async` (0x5ac1),
`weather_location_forecast` (0x5b21),
`weather_location_forecast_async` (0x5b91),
`weather_coord_location_forecast` (0x5c15),
`weather_coord_location_forecast_async` (0x5c81),
`weather_current_location_conditions` (0x5cfd),
`weather_current_location_conditions_async` (0x5d5d),
`weather_location_conditions` (0x5dc1),
`weather_location_conditions_async` (0x5e2d),
`weather_coord_location_conditions` (0x5eb1),
`weather_coord_location_conditions_async` (0x5f19),
`weather_cancel` (0x5f95), `weather_set_http_proxy_credentials` (0x6011).

`QueryResult` fields observed in code: `[1]` status (0 ok, -1 error), `[2]`
service error code, `[3]` PPS data string, `[4]` HTTP status code.

## 7. Coverage and unknowns

- **Verified**: three endpoints, curl options above, SAX parser, element/PPS
  map, QueryResult layout, one link mapping, on-device request paths.
- **Inferred but not individually tested**: which `url` slot maps to each of
  `maps`/`alerts`/`tenday`; exact `watchwarnareas` alert fields.
- **Unknown**: the proxy host/port source (not set through `curl_easy_setopt`
  in this binary; presumably env/system), and whether the server's `images`
  entries were ever fetched by the original client (the QML only uses `links`).
- Static analysis does not establish runtime behavior; runtime facts cite the
  device logs and `cache.json`.
