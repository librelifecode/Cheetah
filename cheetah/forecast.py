"""Open-Meteo's answers made into what Weather shows. Plain functions: no windows, no network."""
import json
import math
from urllib.parse import urlencode

GEOCODE = "https://geocoding-api.open-meteo.com/v1/search"
FORECAST = "https://api.open-meteo.com/v1/forecast"
CURRENT = "temperature_2m,relative_humidity_2m,apparent_temperature,is_day,weather_code,pressure_msl,wind_speed_10m,wind_direction_10m"
HOURLY = "temperature_2m,precipitation_probability,weather_code,is_day"
DAILY = "weather_code,temperature_2m_max,temperature_2m_min,sunrise,sunset,precipitation_probability_max"

# WMO weather code: (what it is called, the picture of it)
CODES = {0: ("Clear", "clear"), 1: ("Mainly Clear", "clear"), 2: ("Partly Cloudy", "partly"), 3: ("Overcast", "cloud"),
         45: ("Fog", "fog"), 48: ("Freezing Fog", "fog"), 51: ("Light Drizzle", "rain"), 53: ("Drizzle", "rain"), 55: ("Heavy Drizzle", "rain"),
         56: ("Freezing Drizzle", "sleet"), 57: ("Freezing Drizzle", "sleet"), 61: ("Light Rain", "rain"), 63: ("Rain", "rain"), 65: ("Heavy Rain", "rain"),
         66: ("Freezing Rain", "sleet"), 67: ("Freezing Rain", "sleet"), 71: ("Light Snow", "snow"), 73: ("Snow", "snow"), 75: ("Heavy Snow", "snow"),
         77: ("Snow Grains", "snow"), 80: ("Light Showers", "rain"), 81: ("Showers", "rain"), 82: ("Violent Showers", "rain"),
         85: ("Snow Showers", "snow"), 86: ("Heavy Snow Showers", "snow"), 95: ("Thunderstorm", "thunder"), 96: ("Thunderstorm with Hail", "thunder"),
         99: ("Thunderstorm with Hail", "thunder")}


def condition(code, day=True):
    """(text, picture). At night a clear or partly cloudy sky has a moon in it."""
    text, picture = CODES.get(code, ("Unknown", "cloud"))
    if not day and picture in ("clear", "partly"): picture += "-night"
    return text, picture


def search_url(name): return GEOCODE + "?" + urlencode(dict(name=name, count=10, language="en", format="json"))


def forecast_url(lat, lon):
    """Always metric: what is shown is converted here, so changing units asks nobody."""
    return FORECAST + "?" + urlencode(dict(latitude="%.4f" % lat, longitude="%.4f" % lon, current=CURRENT, hourly=HOURLY, daily=DAILY, timezone="auto", forecast_days=7), safe=",")


def number(v):
    return float(v) if isinstance(v, (int, float)) and not isinstance(v, bool) and math.isfinite(v) else None


def text(v): return v if isinstance(v, str) else ""


def place(d):
    """A place as it is kept, or None if the dictionary does not say where it is."""
    if not isinstance(d, dict): return None
    lat, lon, name = number(d.get("lat", d.get("latitude"))), number(d.get("lon", d.get("longitude"))), text(d.get("name"))
    if lat is None or lon is None or not name: return None
    return dict(name=name, region=text(d.get("region", d.get("admin1"))), country=text(d.get("country")), lat=lat, lon=lon)


def load_places(value):
    try: found = json.loads(value)
    except (ValueError, TypeError): return []
    return [p for p in map(place, found if isinstance(found, list) else []) if p]


def dump_places(places): return json.dumps(places, ensure_ascii=False)


def parse_search(raw):
    found = raw.get("results") if isinstance(raw, dict) else None
    return [p for p in map(place, found if isinstance(found, list) else []) if p]


def where(p):
    """“Île-de-France, France”, without saying the same thing twice."""
    return ", ".join(x for i, x in enumerate((p["region"], p["country"])) if x and not (i == 0 and x == p["name"]))


def column(table, key, i):
    v = table.get(key)
    return v[i] if isinstance(v, list) and i < len(v) else None


def parse(raw):
    """current, hours (the next 24) and days, with None for whatever is missing."""
    if not isinstance(raw, dict): raise ValueError("not a forecast")
    now, hourly, daily = (raw.get(k) if isinstance(raw.get(k), dict) else {} for k in ("current", "hourly", "daily"))
    if not now and not daily: raise ValueError("not a forecast")
    current = dict(time=text(now.get("time")), temp=number(now.get("temperature_2m")), feels=number(now.get("apparent_temperature")),
                   humidity=number(now.get("relative_humidity_2m")), pressure=number(now.get("pressure_msl")), wind=number(now.get("wind_speed_10m")),
                   direction=number(now.get("wind_direction_10m")), code=now.get("weather_code"), day=now.get("is_day") != 0)
    hours = []
    for i, t in enumerate(hourly.get("time") or []):
        if len(hours) == 24: break
        if not isinstance(t, str) or t[:13] < current["time"][:13]: continue
        hours.append(dict(time=t, temp=number(column(hourly, "temperature_2m", i)), rain=number(column(hourly, "precipitation_probability", i)),
                          code=column(hourly, "weather_code", i), day=column(hourly, "is_day", i) != 0))
    days = []
    for i, t in enumerate(daily.get("time") or []):
        days.append(dict(date=text(t), code=column(daily, "weather_code", i), high=number(column(daily, "temperature_2m_max", i)),
                         low=number(column(daily, "temperature_2m_min", i)), rain=number(column(daily, "precipitation_probability_max", i)),
                         sunrise=text(column(daily, "sunrise", i)), sunset=text(column(daily, "sunset", i))))
    return dict(current=current, hours=hours, days=days)


def imperial_locale(name):
    """Whether the locale's country counts in °F and miles."""
    return name.split(".")[0].split("@")[0].partition("_")[2] in ("US", "LR", "MM")


def units(setting, locale_name): return setting if setting in ("metric", "imperial") else "imperial" if imperial_locale(locale_name) else "metric"


def temp(c, system):
    if c is None: return "–"
    return "%d°" % math.floor((c * 9 / 5 + 32 if system == "imperial" else c) + .5)


def wind(kmh, degrees, system):
    if kmh is None: return "–"
    s = "%.0f mph" % (kmh / 1.609344) if system == "imperial" else "%.0f km/h" % kmh
    if degrees is not None: s += " " + ("N", "NE", "E", "SE", "S", "SW", "W", "NW")[int((degrees % 360) / 45 + .5) % 8]
    return s


def pressure(hpa, system):
    if hpa is None: return "–"
    return "%.2f inHg" % (hpa * .0295300) if system == "imperial" else "%.0f hPa" % hpa


def percent(v): return "–" if v is None else "%.0f%%" % v


def clock(iso): return iso[11:16] or "–"
