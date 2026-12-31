import json
import time
import datetime as dt
from http.server import BaseHTTPRequestHandler, ThreadingHTTPServer

from next_event import read_ical_url, fetch_calendar, next_event, TZ
import spotify

PORT = 8765
CACHE_SEC = 300  # how often we really ask Google (seconds): 5 min

cache = {"at": 0, "data": None}

def get_next():
    if cache["data"] is not None and time.time() - cache["at"] < CACHE_SEC:
        return cache["data"]  # fresh enough -> no Google call
    now = dt.datetime.now(TZ)
    ev = next_event(fetch_calendar(read_ical_url()), now)
    if ev is None:
        data = {"free": True}
    else:
        start, title = ev
        data = {"free": False, "title": title, "start": int(start.timestamp())}  # datetime -> epoch seconds
    cache["at"] = time.time()
    cache["data"] = data
    return data

# Spotify: the clock asks every 5 s; a short cache keeps us far from Spotify's rate limit
SPOTIFY_CACHE_SEC = 3
sp_cache = {"at": 0, "data": None}

def get_spotify():
    if sp_cache["data"] is not None and time.time() - sp_cache["at"] < SPOTIFY_CACHE_SEC:
        return sp_cache["data"]
    data = spotify.now_playing()
    data["age_ms"] = 0  # how old progress_ms is: the clock adds it so the bar doesn't jump
    sp_cache["at"] = time.time()
    sp_cache["data"] = data
    return data

def spotify_cached():
    data = dict(get_spotify())
    data["age_ms"] = int((time.time() - sp_cache["at"]) * 1000)
    return data

def toggle_spotify():
    result = spotify.toggle()
    sp_cache["data"] = None  # the state just changed -> next /spotify asks Spotify again
    return {"ok": result != "no_device", "result": result}

def error_body(e):
    if isinstance(e, spotify.SpotifyError):
        return {"error": str(e)}  # our own short reasons, never a token
    return {"error": type(e).__name__}  # type only: never leak a URL or a secret

GETS = {"/next": get_next, "/spotify": spotify_cached}
POSTS = {"/spotify/toggle": toggle_spotify}

class Handler(BaseHTTPRequestHandler):
    def answer(self, routes):
        fn = routes.get(self.path)
        if fn is None:
            self.send_error(404)  # no such page
            return
        try:
            body = json.dumps(fn()).encode()
            self.send_response(200)
        except Exception as e:
            print(self.path, "failed:", error_body(e))
            body = json.dumps(error_body(e)).encode()
            self.send_response(502)
        self.send_header("Content-Type", "application/json")
        self.send_header("Content-Length", str(len(body)))
        self.end_headers()
        self.wfile.write(body)

    def do_GET(self):
        self.answer(GETS)

    def do_POST(self):  # POST: a link preview or a refresh can never pause your music
        self.answer(POSTS)

    def log_message(self, *args):
        pass  # the clock asks every 5 s: don't fill the log with every request

if __name__ == "__main__":
    print(f"brain listening on port {PORT}")
    ThreadingHTTPServer(("0.0.0.0", PORT), Handler).serve_forever()
