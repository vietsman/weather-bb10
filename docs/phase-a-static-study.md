# Phase A - static study of `libweather.so`

Target: `libweather.so`, SHA-256
`30817e3a5ef1f5840aa54a06957a75facb4e209d14f16ffa9944046acb1dcb62`
(entry point of `sys.weather`).

Method note: the shared REA/Hopper session was occupied by another long
`decompile-all` job during this pass, and no alternate provider is configured
(IDA is installed but has no MCP registration; Ghidra is not set up). Facts
below come from the binary's string table, the shipped QML, and the on-device
shim capture. The function-level attribution (REA `analyze_function` on
`sub_12670` and the datetime builder) remains to be filled in with REA once
Hopper is free; those rows are marked **pending REA**.

## 1. Data contract: `QueryResult` JSON -> model

The network library returns one JSON document (captured on device through the
shim, see `replacement-library.md`). `libweather.so`'s
`ServiceManager::onWeatherDataReady` (address `0x12670`) converts it into
`model.weather` and `model.datetime`.

Keys observed in the captured JSON and in the app's saved model
(`data/cache.json`) show the payload is almost a pass-through:

| JSON key (network) | model key (app) | Notes |
|---|---|---|
| `timestamp` | `timestamp` | epoch |
| `unit` | `unit` | `1` metric, `2` imperial |
| `units` | `units` | map used by QML (`units.temp`, `units.speed`) |
| `locationInfo` | `locationInfo` + merged into stored location | `city` becomes the dropdown label |
| `currentConditions.*` | `currentConditions.*` | `temp`, `feelsLike`, `humid`, `text`, `icon`, `wGust`, `wSpeed`, `wDirText`, `precip`, `uvText`, `windchill` |
| `daily[]` | `daily[]` | `validDate`, `sunrise`, `sunset`, `day{...}`, `night{...}`, `maxTemp`, `minTemp` |
| `hourly[]` | `hourly[]` | consumed by `TabHourly.qml` via `model.hourly` |
| `links` | `links` | `current`, `maps`, `tenday`, `alerts` |
| `alerts` | `alerts` | read by `AlertBar.qml` |
| `observationtime` | `model.datetime.currentConditions` | see section 3 |

String literals present in the binary confirm the keys: `currentConditions`,
`daily`, `hourly`, `alerts`, `datetime`, `elapsedDays`, `observationTime`,
`timeStr`, `validDate`, `sunrise`, `sunset`, `maxTemp`, `minTemp`, `feelsLike`,
`wDirText`, `wSpeed`, `phrase`, `icon`, `locationInfo`, `city`, `admin`,
`country`, `countryCode`, `locationId`, `tzId`, `lbsLocation`, `focus_id`,
`unit_selected`, `locations`, `currentWeatherIcon`.

## 2. `model.datetime` as consumed by QML

From `Components/TodaySquare.qml`, `TodayPortrait.qml`, `TodayLandscape.qml`:

- `model.datetime.currentConditions.observationTime.timeStr`
- `model.datetime.currentConditions.elapsedDays`
- `model.datetime.daily[i].dateString`
- `model.datetime.daily[i].sunrise.timeStr`, `.sunset.timeStr`
- `model.datetime.hourly[i].time`

## 2b. Function map (local exidx + capstone study)

Recovered with `tools/elfstudy.py` (ARM exidx ranges + Thumb-2 disassembly +
PC-relative literal resolution) while the shared Hopper session was busy:

| Address | Role | Strings it loads |
|---|---|---|
| `0x12670`-`0x13660` | `ServiceManager::onWeatherDataReady` | `locationInfo`, `locationId`, `lbsLocation`, `currentWeatherIcon`, `currentConditions`, `icon`, log/error texts |
| `0x2209c`-`0x23698` | datetime model builder | `tzId`, `currentConditions`, `observationTime`, `hourStart`, `dayTime`, `validDate`, `dayOfWeek`, `accessibleDayOfWeek`, `dateString`, `sunrise`, `sunset`, `daily`, `time`, `hourly`, `elapsedDays`, `dummy` |
| `0x1d940`-`0x1dc0c` | elapsed-days post-processing | `currentConditions`, `elapsedDays` |
| `0xa6f0`-`0xa9bc` | date/time formatter/parser | `h:mm`, `H:mm`, `MMMM d`, `EEEE, MMMM d`, `EEEE`, `h:m AP`, `h AP` |
| `0xc1e0`-`0xd084` | ICU-based time formatter | `time`, `timeStr`, `ampmOnLeft`, `ampmOnRight`, `00:00` |

`onWeatherDataReady` hard-codes only container-level keys and passes the rest
through, which matches the observed near pass-through JSON -> model behavior.

## 3. `elapsedDays` and `observationTime`

- Source JSON field: `currentConditions.observationtime`; the datetime builder
  at `0x2209c` loads `observationTime` and `elapsedDays`, and `0x1d940`
  post-processes them (we verified the model changes when it is supplied: a
  numeric epoch produced `"20808 day(s) ago"`, i.e. epoch-based arithmetic).
- Time format literals in the binary (`0xa6f0`): `h:mm`, `H:mm`, `MMMM d`,
  `EEEE, MMMM d`, `EEEE`, `h:m AP`, `h AP`. These are Qt date/time formats, so
  the value is expected to be a **time string** (e.g. `8:44 AM`), not an epoch
  number.
- Hypothesis: `observationTime` is parsed as a `QTime`, combined with the
  current date, and `elapsedDays` is the difference in days.
- Test status: the replacement now sends `"observationtime":"8:44 AM"`; visual
  verification pending.

## 4. High/low temperature

- `ForecastListItem.qml` and `Future*.qml` read `ListItemData.maxTemp` /
  `minTemp` from `daily[]`; both are supplied and render in the forecast strip.
- The partially visible `High: --°C` label does not exist in any shipped QML
  file, so it is built in C++ (probably from graph/hour data). **Pending REA**:
  locate its format string and model source.

## 5. LocationManager settings schema

File: `data/settings/settings.json` (written by `libweather.so`, not by the
network library).

```json
{
  "focus_id": 1,
  "unit_selected": 1,
  "prompt_remove_lbs_dialog": false,
  "locations": [
    { "city": "Current City", "admin": "State", "country": "Country",
      "locationId": "LBS_LOCATION_ID", "lbsLocation": true },
    { "city": "Edmonton", "admin": "Alberta", "country": "Canada",
      "countryCode": "CA", "locationId": "AW&cityId:53.5501,-113.4687",
      "lat": 53.5501, "lon": -113.4687, "tzId": "GMT-6:00",
      "tzOffset": -6, "locale": "en_US", "currentWeatherIcon": 38 }
  ]
}
```

The app merges `locationInfo` from each weather response into the focused
entry, which is why `city`/`admin`/`countryCode` must be supplied by the
network library (see `replacement-library.md`).

## 6. Evidence status

| Fact | Confidence | Source |
|---|---|---|
| JSON payload shape | observed | on-device shim capture (`device-data/wlshim.log`) |
| model keys | observed | `cache.json` + QML |
| datetime fields | observed | QML |
| observationtime formats | observed literals, behavior inferred | `tools/elfstudy.py` on `0xa6f0` |
| function attribution | derived | exidx ranges + capstone literal resolution |
| `High` label source | **pending REA** | not in QML, not in the binary's string table |
