import json
import unittest

from cheetah import forecast

ANSWER = json.loads("""{"current":{"time":"2026-12-24T05:15","temperature_2m":8.5,"relative_humidity_2m":88,"apparent_temperature":6.4,"is_day":0,"weather_code":3,
"pressure_msl":1027.0,"wind_speed_10m":8.1,"wind_direction_10m":238},
"hourly":{"time":["2026-12-24T04:00","2026-12-24T05:00","2026-12-24T06:00"],"temperature_2m":[8,8.5,null],"precipitation_probability":[0,10],"weather_code":[3,61,71],"is_day":[0,0,1]},
"daily":{"time":["2026-12-24","2026-12-25"],"weather_code":[3,95],"temperature_2m_max":[11.2,null],"temperature_2m_min":[5.1,4],"sunrise":["2026-12-24T08:43",null],
"sunset":["2026-12-24T16:57"],"precipitation_probability_max":[20,80]}}""")


class Forecast(unittest.TestCase):
    def test_parse(self):
        d = forecast.parse(ANSWER)
        self.assertEqual((d["current"]["temp"], d["current"]["day"]), (8.5, False))
        self.assertEqual([h["time"][11:] for h in d["hours"]], ["05:00", "06:00"])
        self.assertEqual((d["hours"][1]["temp"], d["hours"][1]["rain"]), (None, None))
        self.assertEqual((d["days"][1]["high"], d["days"][1]["sunrise"], d["days"][1]["sunset"]), (None, "", ""))
        for bad in (None, [], {}, {"error": True}):
            self.assertRaises(ValueError, forecast.parse, bad)
        self.assertIsNone(forecast.parse({"current": {"temperature_2m": "warm"}})["current"]["temp"])

    def test_codes(self):
        self.assertEqual(forecast.condition(0), ("Clear", "clear"))
        self.assertEqual(forecast.condition(2, False), ("Partly Cloudy", "partly-night"))
        self.assertEqual(forecast.condition(95)[1], "thunder")
        self.assertEqual(forecast.condition(None), ("Unknown", "cloud"))

    def test_units(self):
        self.assertEqual(forecast.units("", "en_US.UTF-8"), "imperial")
        self.assertEqual(forecast.units("", "en_GB.UTF-8"), "metric")
        self.assertEqual(forecast.units("metric", "en_US.UTF-8"), "metric")
        self.assertEqual((forecast.temp(100, "imperial"), forecast.temp(-.4, "metric"), forecast.temp(None, "metric")), ("212°", "0°", "–"))
        self.assertEqual(forecast.wind(16.09344, 350, "imperial"), "10 mph N")
        self.assertEqual(forecast.pressure(1013.25, "imperial"), "29.92 inHg")

    def test_places(self):
        found = forecast.parse_search({"results": [{"name": "Paris", "latitude": 48.85, "longitude": 2.35, "country": "France", "admin1": "Île-de-France"}, {"name": "Nowhere"}]})
        self.assertEqual(len(found), 1)
        self.assertEqual(forecast.load_places(forecast.dump_places(found)), found)
        self.assertEqual(forecast.where(found[0]), "Île-de-France, France")
        for bad in ("", "{", "3", '[1, {"name": "x"}]'): self.assertEqual(forecast.load_places(bad), [])
        self.assertEqual(forecast.parse_search({}), [])

    def test_urls(self):
        self.assertIn("name=New+York", forecast.search_url("New York"))
        self.assertIn("latitude=48.8500", forecast.forecast_url(48.85, 2.35))


class Privacy(unittest.TestCase):
    def test_nothing_is_fetched_until_allowed(self):
        from cheetah.apps import weather
        calls, was = [], (weather.fetch, weather.allowed)
        weather.fetch, weather.allowed = calls.append, lambda: False
        try: weather.later("https://example.invalid/", None)
        finally: weather.fetch, weather.allowed = was
        self.assertEqual(calls, [])


if __name__ == "__main__": unittest.main()
