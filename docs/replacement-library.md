# Replacement `libweatherlib.so.1` (Option C)

Our own implementation of the Weather app's network library, built from
`replacement/weatherlib.c` with the BB10 NDK (`qcc`, armle-v7). It talks to
Open-Meteo directly and produces the JSON `QueryResult` that the stock
`libweather.so` consumes. No XML layer, no fallback to the original library.

## Recovered ABI

The library exports 17 `weather_*` functions (see
[`server-surface-inventory.md`](server-surface-inventory.md)). They all return
`0` on success, `10` on out-of-memory, `12` when `weather_init` was not called.

Async functions take an out-pointer that receives the request handle (the
`pthread_t`), stored by the app and passed back to `weather_cancel`.

The app callback is invoked as:

```
callback(const char *id, u32 q0, u32 q1, u32 q2, u32 q3, u32 q4)
```

- `id` - the search query or location id (no id for current-location calls)
- `q0` - request sequence number
- `q1` - status: `0` success, `0xffffffff` error
- `q2` - error code (e.g. `8` location unavailable)
- `q3` - the JSON payload (heap string)
- `q4` - 0

Verified by the shim capture on the device:

```
search id=edmonton q0=00000010 q1=00000000 q2=00000000 q3=11e17948 q4=00000000
current id=(null) q0=0000000e q1=ffffffff q2=00000008 q3=00000000 q4=00000000
```

## JSON contract

Search:

```json
{"locationList":[{"locationId":"AW&cityId:53.5501,-113.4687",
  "city":"Edmonton","admin":"Alberta","country":"Canada",
  "countryCode":"CA","locale":"en_US"}],"locationCount":10}
```

Weather:

```json
{"timestamp":1797841542,"unit":2,"units":{},
 "locationInfo":{"locale":"en_US","city":"Edmonton","locationId":"AW&cityId:...",
   "lat":53.55,"lon":-113.46,"tzOffset":-6,"tzId":"GMT-6:00"},
 "currentConditions":{"temp":17,"feelsLike":9,"humid":69,"text":"Overcast",
   "icon":38,"wGust":10,"wSpeed":5,"wDirText":"ENE","precip":0,
   "uvText":"0.5","windchill":9,"observationTime":1797853500},
 "daily":[{"validDate":...,"sunrise":...,"sunset":...,
   "day":{"bluntPhrase":"Snow","phrase":"Snow","icon":22,"wSpeed":8,
          "wDirText":"NE","uv":0},
   "night":{...},"maxTemp":18,"minTemp":12}, ... five entries],
 "hourly":[{"time":1797853200,"icon":4,"temp":-8,
   "feelsLike":-12,"precip":0,"text":"Overcast"}, ...],
 "alerts":[{"headline":"Snowfall warning - snowfall warning"}],
 "links":{"current":"https://open-meteo.com/",
          "maps":"https://www.windy.com/...","tenday":"https://www.windy.com/...",
          "alerts":"https://weather.gc.ca/"}}
```

`unit` is `1` for metric and `2` for imperial (same convention as the original
`sub_5264`). The app appends `&metric=<n>` to link URLs.

## Implementation notes

- Open-Meteo forecast: `api.open-meteo.com/v1/forecast` with `current`,
  `hourly`, `daily`, `timezone=auto`, `forecast_days=5`, `forecast_hours=24`;
  `temperature_unit=fahrenheit&wind_speed_unit=mph` when `unit == 2`.
- Geocoding: `geocoding-api.open-meteo.com/v1/search`.
- Location ids are `AW&cityId:<lat>,<lon>`; the library accepts bare
  `cityId:<lat>,<lon>` and plain `lat,lon` too, and geocodes a plain city name.
- The app merges `locationInfo` into its stored location. The library always
  fills `city`, `admin`, `country` and `countryCode`: from the Open-Meteo
  geocoding hit when the app searched by name, or from BigDataCloud reverse
  geocoding when the app supplied coordinates. No side files are written.
- Alerts come from NWS (US), ECCC `api.weather.gc.ca` (Canada) and MeteoAlarm
  feeds (Europe), normalized to `alerts[].headline` plus a `links.alerts` page.
- WMO weather codes map to the app's bundled icon numbers (1-44) and plain
  English text.
- HTTPS uses the device libcurl with peer verification disabled (the 2013 CA
  store cannot validate modern chains); documented as a deliberate trade-off.

## Build and deploy

```sh
docker run --rm -v "$PWD:/src" -w /src yamsergey/bb10-ndk:0.6 bash -c '
  source /root/bbndk/bbndk-env_10_3_1_995.sh >/dev/null
  cd replacement
  qcc -Vgcc_ntoarmv7le -std=gnu99 -shared -fPIC \
      -Wl,-soname,libweatherlib.so.1 -o libweatherlib.so.1 weatherlib.c -lcurl'
```

Install as a shadow library (the app's descriptor puts `app/native/lib`
first on `LD_LIBRARY_PATH`):

```
/apps/sys.weather.gYABgKOf0EhVEWtCxrbBQ00sPSg/native/lib/libweatherlib.so.1
```

owned by `apps:10098`, mode 755. Revert by deleting that file.

## Verification status

- Search list, current conditions, five-day forecast, hourly list and unit
  switch render in the app.
- `observationTime` is a numeric epoch and the bogus elapsed-days label is gone.
- Current-location requests use the OS location manager (30 s, same as stock)
  and fall back to BigDataCloud IP-based location when no GPS fix is available.
- Alerts were added for US/Canada/Europe; the menu item stays disabled for a
  location with no active alerts, by design.
