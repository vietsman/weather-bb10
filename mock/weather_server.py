#!/usr/bin/env python3
"""Mock BlackBerry Weather backend.

Speaks the XML dialect that the stock BB10 Weather app expects from
AccuWeather's retired `rimbb10.accu-weather.com/widget/rimbb10/` endpoints,
but fills it with live data from Open-Meteo (no API key required).

The phone runs a patched libweatherlib.so.1 whose three URL literals point at
http://s:8080/... ; the phone's /etc/hosts maps `s` to the machine running this
server.

Routes (matched by suffix, any prefix works):

  .../weather-data.asp?latitude=43.46&longitude=-80.52&langid=0&metric=1
  .../weather-data.asp?location=<city or "lat,lon">&langid=0&metric=1
  .../city-find.asp?location=<text>&langid=0

Every request is appended to requests.log with its full query string and
headers, so the client's real URL construction can be observed.
"""
import datetime as dt
import json
import math
import os
import pathlib
import sys
import threading
import urllib.parse
import urllib.request
import xml.sax.saxutils as sx
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

HERE = pathlib.Path(__file__).resolve().parent
LOG = HERE / "requests.log"
PORT = 8091

OPEN_METEO = "https://api.open-meteo.com/v1/forecast"
OPEN_METEO_GEOCODE = "https://geocoding-api.open-meteo.com/v1/search"

_cache = {}
_cache_lock = threading.Lock()


def log(msg: str) -> None:
    line = f"{dt.datetime.now().isoformat(timespec='seconds')} {msg}"
    print(line, flush=True)
    with LOG.open("a") as fh:
        fh.write(line + "\n")


def http_json(url: str):
    with _cache_lock:
        hit = _cache.get(url)
    if hit is not None:
        return hit
    req = urllib.request.Request(url, headers={"User-Agent": "bb10-weather-mock/1.0"})
    with urllib.request.urlopen(req, timeout=20) as resp:
        data = json.load(resp)
    with _cache_lock:
        if len(_cache) > 256:
            _cache.clear()
        _cache[url] = data
    return data


# ---------------------------------------------------------------- Open-Meteo

def fetch_forecast(lat: float, lon: float):
    url = (OPEN_METEO + "?latitude=%.4f&longitude=%.4f" % (lat, lon)
           + "&current=temperature_2m,relative_humidity_2m,apparent_temperature,is_day,precipitation,"
             "weather_code,cloud_cover,pressure_msl,wind_speed_10m,wind_direction_10m,wind_gusts_10m"
           + "&hourly=temperature_2m,apparent_temperature,precipitation,weather_code,wind_speed_10m,"
             "relative_humidity_2m,visibility"
           + "&daily=weather_code,temperature_2m_max,temperature_2m_min,sunrise,sunset,uv_index_max,"
             "precipitation_sum,wind_speed_10m_max,wind_direction_10m_dominant"
           + "&timezone=auto&forecast_days=10&past_hours=0&forecast_hours=48")
    return http_json(url)


def geocode(name: str):
    url = OPEN_METEO_GEOCODE + "?name=%s&count=10&language=en&format=json" % urllib.parse.quote(name)
    return http_json(url)


# ---------------------------------------------------------------- formatting

# WMO weather codes -> AccuWeather widget icon numbers (1..44, see images/WeatherIcons)
WMO_ICON_DAY = {
    0: 1, 1: 2, 2: 3, 3: 4, 45: 11, 48: 11,
    51: 12, 53: 12, 55: 12, 56: 12, 57: 12,
    61: 18, 63: 18, 65: 18, 66: 18, 67: 18,
    71: 22, 73: 22, 75: 22, 77: 22,
    80: 12, 81: 12, 82: 12, 85: 22, 86: 22,
    95: 15, 96: 15, 99: 15,
}
WMO_ICON_NIGHT = {
    0: 33, 1: 34, 2: 35, 3: 38, 45: 11, 48: 11,
    51: 39, 53: 39, 55: 39, 56: 39, 57: 39,
    61: 40, 63: 40, 65: 40, 66: 40, 67: 40,
    71: 44, 73: 44, 75: 44, 77: 44,
    80: 39, 81: 39, 82: 39, 85: 44, 86: 44,
    95: 41, 96: 41, 99: 41,
}
WMO_TEXT = {
    0: "Clear", 1: "Mainly clear", 2: "Partly cloudy", 3: "Overcast",
    45: "Fog", 48: "Rime fog", 51: "Light drizzle", 53: "Drizzle", 55: "Heavy drizzle",
    56: "Freezing drizzle", 57: "Freezing drizzle", 61: "Light rain", 63: "Rain",
    65: "Heavy rain", 66: "Freezing rain", 67: "Freezing rain", 71: "Light snow",
    73: "Snow", 75: "Heavy snow", 77: "Snow grains", 80: "Light showers",
    81: "Showers", 82: "Heavy showers", 85: "Snow showers", 86: "Snow showers",
    95: "Thunderstorm", 96: "Thunderstorm with hail", 99: "Thunderstorm with hail",
}


def icon_for(code: int, is_day: bool) -> int:
    table = WMO_ICON_DAY if is_day else WMO_ICON_NIGHT
    return table.get(int(code), 3 if is_day else 35)


def text_for(code: int) -> str:
    return WMO_TEXT.get(int(code), "Unknown")


def compass(deg: float) -> str:
    names = ["N", "NNE", "NE", "ENE", "E", "ESE", "SE", "SSE",
             "S", "SSW", "SW", "WSW", "W", "WNW", "NW", "NNW"]
    return names[int((deg % 360) / 22.5 + 0.5) % 16]


def esc(value) -> str:
    return sx.escape(str(value))


def el(name: str, value) -> str:
    return f"<{name}>{esc(value)}</{name}>"


def convert_temp(celsius: float, metric: bool) -> float:
    return round(celsius, 1) if metric else round(celsius * 9 / 5 + 32, 1)


def convert_wind(kmh: float, metric: bool) -> float:
    return round(kmh, 1) if metric else round(kmh * 0.621371, 1)


def parse_obsdate(value: str):
    try:
        return dt.datetime.fromisoformat(value)
    except ValueError:
        return dt.datetime.now()


# ---------------------------------------------------------------- XML builders

def build_weather_xml(forecast, meta, metric: bool) -> str:
    cur = forecast["current"]
    daily = forecast["daily"]
    hourly = forecast["hourly"]
    is_day = bool(cur.get("is_day", 1))

    t = lambda c: convert_temp(c, metric)
    w = lambda k: convert_wind(k, metric)
    units = "C" if metric else "F"
    now = dt.datetime.now()
    offset_hours = int(forecast.get("utc_offset_seconds", 0)) // 3600
    if "MOCK_GMTOFF" in os.environ:
        offset_hours = int(os.environ["MOCK_GMTOFF"])

    high = t(daily["temperature_2m_max"][0])
    low = t(daily["temperature_2m_min"][0])
    sunrise = daily["sunrise"][0][11:16]
    sunset = daily["sunset"][0][11:16]

    out = ['<?xml version="1.0" encoding="UTF-8"?>', "<weather>"]
    out.append(el("units", units))
    out.append("<local>")
    out.append(el("city", meta.get("city", "Unknown")))
    out.append(el("adminArea", meta.get("adminArea", "")))
    out.append(el("country", meta.get("country", "")))
    out.append(el("code", meta.get("countryCode", "")))
    out.append(el("cityId", meta.get("cityId", "")))
    out.append(el("postalCode", meta.get("postalCode", "")))
    out.append(el("lat", "%.4f" % meta["lat"]))
    out.append(el("lon", "%.4f" % meta["lon"]))
    out.append(el("currentGmtOffset", offset_hours))
    out.append("</local>")

    out.append("<currentconditions>")
    out.append(el("temperature", t(cur["temperature_2m"])))
    out.append(el("realfeel", t(cur["apparent_temperature"])))
    out.append(el("humidity", cur["relative_humidity_2m"]))
    out.append(el("weathertext", text_for(cur["weather_code"])))
    out.append(el("weathericon", icon_for(cur["weather_code"], is_day)))
    out.append(el("windgusts", w(cur["wind_gusts_10m"])))
    out.append(el("windspeed", w(cur["wind_speed_10m"])))
    out.append(el("winddirection", compass(cur["wind_direction_10m"])))
    out.append(el("precip", cur["precipitation"]))
    out.append(el("uvindex", daily["uv_index_max"][0] or 0))
    out.append(el("index", daily["uv_index_max"][0] or 0))
    out.append(el("windchill", t(cur["apparent_temperature"])))
    out.append(el("obsdate", f"{now.month}/{now.day}/{now.year}"))
    out.append(el("sunrise", sunrise))
    out.append(el("sunset", sunset))
    out.append(el("url", "http://mock.test/current"))
    out.append(el("txtshort", text_for(cur["weather_code"])))
    out.append(el("txtlong", text_for(cur["weather_code"]) + " in " + meta.get("city", "")))
    out.append(el("hightemperature", high))
    out.append(el("lowtemperature", low))
    out.append(el("maxuv", daily["uv_index_max"][0] or 0))
    out.append(el("time", now.strftime("%H:%M")))
    out.append("</currentconditions>")

    out.append("<forecast>")
    for i, date in enumerate(daily["time"][:5]):
        code = daily["weather_code"][i]
        sunrise_i = daily["sunrise"][i][11:16]
        sunset_i = daily["sunset"][i][11:16]
        out.append("<day>")
        out.append(el("number", i))
        day = dt.date.fromisoformat(date)
        out.append(el("obsdate", f"{day.month}/{day.day}/{day.year}"))
        out.append(el("sunrise", sunrise_i))
        out.append(el("sunset", sunset_i))
        out.append("<daytime>")
        out.append(el("txtshort", text_for(code)))
        out.append(el("txtlong", text_for(code)))
        out.append(el("weathericon", icon_for(code, True)))
        out.append(el("hightemperature", t(daily["temperature_2m_max"][i])))
        out.append(el("lowtemperature", t(daily["temperature_2m_min"][i])))
        out.append(el("windspeed", w(daily["wind_speed_10m_max"][i])))
        out.append(el("winddirection", compass(daily["wind_direction_10m_dominant"][i])))
        out.append(el("maxuv", daily["uv_index_max"][i] or 0))
        out.append("</daytime>")
        out.append("<nighttime>")
        out.append(el("txtshort", text_for(code)))
        out.append(el("txtlong", text_for(code)))
        out.append(el("weathericon", icon_for(code, False)))
        out.append(el("hightemperature", t(daily["temperature_2m_max"][i])))
        out.append(el("lowtemperature", t(daily["temperature_2m_min"][i])))
        out.append(el("windspeed", w(daily["wind_speed_10m_max"][i])))
        out.append(el("winddirection", compass(daily["wind_direction_10m_dominant"][i])))
        out.append(el("maxuv", 0))
        out.append("</nighttime>")
        out.append("</day>")
    out.append("</forecast>")

    out.append("<hourly>")
    for i in range(min(24, len(hourly["time"]))):
        when = parse_obsdate(hourly["time"][i])
        out.append("<hour>")
        out.append(el("time", when.strftime("%H:%M")))
        out.append(el("weathericon", icon_for(hourly["weather_code"][i], 6 <= when.hour < 20)))
        out.append(el("temperature", t(hourly["temperature_2m"][i])))
        out.append(el("realfeel", t(hourly["apparent_temperature"][i])))
        out.append(el("precip", hourly["precipitation"][i]))
        out.append(el("txtshort", text_for(hourly["weather_code"][i])))
        out.append("</hour>")
    out.append("</hourly>")

    out.append(el("mobileLink", esc("http://mock.test/provider")))
    out.append("</weather>")
    return "".join(out)


def build_city_xml(result) -> str:
    """AccuWeather city-find dialect: everything is an attribute.

    <citylist us="<count>" intl="<count>">
      <location city="..." country="..." countryCode="..." adminArea="..."
                location="cityId:<lat>,<lon>"/>
    The client composes the stored location id as "AW&" + location.
    """
    rows = result.get("results") or []
    us_count = sum(1 for r in rows if r.get("country_code") == "US")
    intl_count = len(rows) - us_count
    q = lambda v: sx.escape(str(v), {'"': "&quot;"})
    out = ['<?xml version="1.0" encoding="UTF-8"?>',
           f'<citylist us="{us_count}" intl="{intl_count}">']
    for row in rows:
        out.append(
            '<location city="%s" country="%s" countryCode="%s" adminArea="%s" location="%s"/>' % (
                q(row.get("name", "")), q(row.get("country", "")),
                q(row.get("country_code", "")), q(row.get("admin1", "")),
                q("cityId:%.4f,%.4f" % (row["latitude"], row["longitude"]))))
    out.append("</citylist>")
    return "".join(out)


def fallback_forecast():
    now = dt.datetime.now()
    hours = [(now + dt.timedelta(hours=h)).strftime("%Y-%m-%dT%H:00") for h in range(48)]
    days = [(now + dt.timedelta(days=d)).strftime("%Y-%m-%d") for d in range(10)]
    return {
        "utc_offset_seconds": 0,
        "current": {"temperature_2m": 12.0, "apparent_temperature": 11.0, "relative_humidity_2m": 60,
                    "is_day": 1, "precipitation": 0.0, "weather_code": 2, "cloud_cover": 40,
                    "pressure_msl": 1015, "wind_speed_10m": 12.0, "wind_direction_10m": 270,
                    "wind_gusts_10m": 20.0},
        "hourly": {"time": hours, "temperature_2m": [12.0] * 48, "apparent_temperature": [11.0] * 48,
                   "precipitation": [0.0] * 48, "weather_code": [2] * 48, "wind_speed_10m": [12.0] * 48,
                   "relative_humidity_2m": [60] * 48, "visibility": [20000] * 48},
        "daily": {"time": days, "weather_code": [2] * 10, "temperature_2m_max": [16.0] * 10,
                  "temperature_2m_min": [7.0] * 10, "sunrise": [d + "T07:30" for d in days],
                  "sunset": [d + "T17:00" for d in days], "uv_index_max": [2.0] * 10,
                  "precipitation_sum": [0.0] * 10, "wind_speed_10m_max": [15.0] * 10,
                  "wind_direction_10m_dominant": [270] * 10},
    }


# ---------------------------------------------------------------- HTTP

class Handler(BaseHTTPRequestHandler):
    server_version = "BBWeatherMock/1.0"

    def log_message(self, fmt, *args):
        pass

    def do_GET(self):
        parsed = urllib.parse.urlparse(self.path)
        query = urllib.parse.parse_qs(parsed.query, keep_blank_values=True)
        q = {k: v[0] for k, v in query.items()}
        log(f"GET {self.path}  UA={self.headers.get('User-Agent')!r}")

        try:
            if parsed.path.endswith("city-find.asp") or parsed.path.endswith("city-find2.asp"):
                name = q.get("location", "")
                custom = HERE / "custom-city.xml"
                if "custom" in name and custom.exists():
                    body = custom.read_bytes()
                    ctype = "text/xml; charset=utf-8"
                    self.send_response(200)
                    self.send_header("Content-Type", ctype)
                    self.send_header("Content-Length", str(len(body)))
                    self.end_headers()
                    self.wfile.write(body)
                    return
                try:
                    result = geocode(name)
                except Exception as exc:  # keep the UI usable offline
                    log(f"geocode failed: {exc!r}")
                    result = {"results": []}
                body = build_city_xml(result).encode()
                ctype = "text/xml; charset=utf-8"
            else:
                metric = q.get("metric", "1") in ("1", "true", "C")
                meta = {}
                custom = HERE / "custom.xml"
                if "location" in q and "custom" in q["location"] and custom.exists():
                    body = custom.read_bytes()
                    ctype = "text/xml; charset=utf-8"
                    self.send_response(200)
                    self.send_header("Content-Type", ctype)
                    self.send_header("Content-Length", str(len(body)))
                    self.end_headers()
                    self.wfile.write(body)
                    return
                if "latitude" in q and "longitude" in q:
                    lat, lon = float(q["latitude"]), float(q["longitude"])
                    meta = {"lat": lat, "lon": lon, "city": "%.2f, %.2f" % (lat, lon)}
                else:
                    loc = q.get("location", "")
                    if "cityId:" in loc:
                        loc = loc.rsplit(":", 1)[-1]
                    try:
                        lat_s, lon_s = loc.split(",")
                        lat, lon = float(lat_s), float(lon_s)
                        meta = {"lat": lat, "lon": lon, "city": loc}
                    except ValueError:
                        try:
                            hits = geocode(loc).get("results") or []
                        except Exception as exc:
                            log(f"geocode failed: {exc!r}")
                            hits = []
                        if hits:
                            h = hits[0]
                            lat, lon = h["latitude"], h["longitude"]
                            meta = {"lat": lat, "lon": lon, "city": h.get("name", loc),
                                    "adminArea": h.get("admin1", ""), "country": h.get("country", ""),
                                    "countryCode": h.get("country_code", ""),
                                    "cityId": "%.4f,%.4f" % (lat, lon)}
                        else:
                            lat, lon = 43.4643, -80.5204  # Waterloo, ON
                            meta = {"lat": lat, "lon": lon, "city": loc or "Waterloo"}
                try:
                    forecast = fetch_forecast(lat, lon)
                except Exception as exc:
                    log(f"Open-Meteo failed ({exc!r}); serving fallback data")
                    forecast = fallback_forecast()
                meta.setdefault("cityId", "%.4f,%.4f" % (meta["lat"], meta["lon"]))
                body = build_weather_xml(forecast, meta, metric).encode()
                ctype = "text/xml; charset=utf-8"
        except Exception as exc:
            log(f"500 {exc!r}")
            body = f"<error>{esc(exc)}</error>".encode()
            ctype = "text/xml"

        self.send_response(200)
        self.send_header("Content-Type", ctype)
        self.send_header("Content-Length", str(len(body)))
        self.send_header("X-CLIENT-CACHE-TIME", "5")
        self.end_headers()
        self.wfile.write(body)


def main() -> int:
    server = ThreadingHTTPServer(("0.0.0.0", PORT), Handler)
    log(f"mock weather server listening on 0.0.0.0:{PORT}")
    try:
        server.serve_forever()
    except KeyboardInterrupt:
        pass
    return 0


if __name__ == "__main__":
    sys.exit(main())
