"""Spotify for the clock: what's playing now + pause/play.

Secrets live OUTSIDE the repo:
  ~/.pixelclock.env            SPOTIFY_CLIENT_ID=... and SPOTIFY_CLIENT_SECRET=...
  ~/.pixelclock-spotify.json   {"refresh_token": "..."}  (written by spotify_auth.py, chmod 600)

Only the standard library: like server.py, nothing new to pip install.
"""
import os
import json
import time
import base64
import urllib.parse
import urllib.request
import urllib.error

ENV_PATH = os.path.expanduser("~/.pixelclock.env")
TOKEN_PATH = os.path.expanduser("~/.pixelclock-spotify.json")
API = "https://api.spotify.com/v1"
TOKEN_URL = "https://accounts.spotify.com/api/token"
TIMEOUT = 5  # seconds: fail fast, the clock asks again in a few seconds

_access = {"token": None, "until": 0}  # access token lives ~1 hour; we keep it in memory only


class SpotifyError(Exception):
    """Something went wrong. The message is a short reason, never a token."""


def read_env(key):
    with open(ENV_PATH) as f:
        for line in f:
            if line.startswith(key + "="):
                return line.split("=", 1)[1].strip()
    raise SpotifyError(f"{key} missing in ~/.pixelclock.env")


def basic_auth():
    pair = f"{read_env('SPOTIFY_CLIENT_ID')}:{read_env('SPOTIFY_CLIENT_SECRET')}"
    return "Basic " + base64.b64encode(pair.encode()).decode()


def save_refresh_token(token):
    # open with 600 from the first byte: the file is never readable by others, not even for a moment
    fd = os.open(TOKEN_PATH, os.O_WRONLY | os.O_CREAT | os.O_TRUNC, 0o600)
    with os.fdopen(fd, "w") as f:
        json.dump({"refresh_token": token}, f)


def token_request(form):
    """POST to Spotify's token endpoint (used by the refresh here and by spotify_auth.py)."""
    req = urllib.request.Request(
        TOKEN_URL,
        data=urllib.parse.urlencode(form).encode(),
        headers={"Authorization": basic_auth(), "Content-Type": "application/x-www-form-urlencoded"},
    )
    try:
        with urllib.request.urlopen(req, timeout=TIMEOUT) as r:
            return json.load(r)
    except urllib.error.HTTPError as e:
        raise SpotifyError(f"token HTTP {e.code}") from None


def access_token():
    if _access["token"] and time.time() < _access["until"]:
        return _access["token"]
    try:
        with open(TOKEN_PATH) as f:
            refresh = json.load(f)["refresh_token"]
    except FileNotFoundError:
        raise SpotifyError("not authorized: run spotify_auth.py once") from None
    data = token_request({"grant_type": "refresh_token", "refresh_token": refresh})
    _access["token"] = data["access_token"]
    _access["until"] = time.time() + data.get("expires_in", 3600) - 60  # renew a minute early
    if data.get("refresh_token"):  # Spotify sometimes rotates it -> keep the new one
        save_refresh_token(data["refresh_token"])
    return _access["token"]


def call(method, path):
    """One Web API call. Returns (status, parsed JSON or None). Retries once after a 401."""
    for attempt in (1, 2):
        req = urllib.request.Request(API + path, method=method,
                                     headers={"Authorization": "Bearer " + access_token()})
        if method == "PUT":
            req.data = b""  # PUT needs a body, even an empty one
        try:
            with urllib.request.urlopen(req, timeout=TIMEOUT) as r:
                body = r.read()
                return r.status, (json.loads(body) if body else None)
        except urllib.error.HTTPError as e:
            if e.code == 401 and attempt == 1:  # token expired early -> get a new one, try again
                _access["token"] = None
                continue
            return e.code, None
    return 401, None


def now_playing():
    """What the clock needs, nothing more."""
    status, data = call("GET", "/me/player/currently-playing")
    if status == 204:  # nothing is playing anywhere
        return {"playing": False}
    if status != 200:
        raise SpotifyError(f"HTTP {status}")
    if not data or not data.get("item"):  # an ad, or a podcast that hides its item
        return {"playing": False}
    item = data["item"]
    artists = item.get("artists") or []
    album = item.get("album") or {}
    return {
        "playing": bool(data.get("is_playing")),
        "id": item.get("id") or "",
        "title": item.get("name", "").strip(),
        "artist": artists[0]["name"].strip() if artists else "",
        "album": album.get("name", "").strip(),
        "progress_ms": data.get("progress_ms") or 0,
        "duration_ms": item.get("duration_ms") or 0,
    }


def toggle():
    """Pause if playing, play if paused. Returns "paused", "playing" or "no_device"."""
    playing = now_playing()["playing"]
    status, _ = call("PUT", "/me/player/pause" if playing else "/me/player/play")
    if status == 404:  # NO_ACTIVE_DEVICE: the phone/app went to sleep
        return "no_device"
    if status not in (200, 202, 204):
        raise SpotifyError(f"HTTP {status}")
    return "paused" if playing else "playing"


if __name__ == "__main__":  # step 2 test: play a song on your phone, then run this
    d = now_playing()
    if d.get("title"):
        print(("PLAYING" if d["playing"] else "PAUSED"), "-", d["artist"], "-", d["title"],
              f"({d['progress_ms'] // 1000}s / {d['duration_ms'] // 1000}s)")
    else:
        print("NOTHING")
