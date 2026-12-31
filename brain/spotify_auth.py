"""Run ONCE (step 1): lets the brain act for your Spotify account.

  cd ~/projects/pixel-clock/brain && .venv/bin/python spotify_auth.py

1. It prints a link. Open it in any browser and press "Agree".
2. Spotify sends the browser to http://127.0.0.1:8888/callback?code=...
   The page will say it can't connect. That's expected: nothing listens there.
3. Copy the WHOLE address from the address bar and paste it here.
It saves a refresh token to ~/.pixelclock-spotify.json (chmod 600, outside the repo).
"""
import secrets
import urllib.parse

from spotify import read_env, token_request, save_refresh_token, TOKEN_PATH

REDIRECT = "http://127.0.0.1:8888/callback"  # must match the Dashboard exactly ("localhost" is not allowed)
SCOPES = "user-read-currently-playing user-read-playback-state user-modify-playback-state"

state = secrets.token_urlsafe(16)  # proves the answer belongs to THIS request
link = "https://accounts.spotify.com/authorize?" + urllib.parse.urlencode({
    "client_id": read_env("SPOTIFY_CLIENT_ID"),
    "response_type": "code",
    "redirect_uri": REDIRECT,
    "scope": SCOPES,
    "state": state,
})
print("Open this link, press Agree:\n\n" + link + "\n")
pasted = input("Paste the address you landed on: ").strip()

q = urllib.parse.parse_qs(urllib.parse.urlparse(pasted).query)
if q.get("state", [""])[0] != state:
    raise SystemExit("state doesn't match: start again")
if "code" not in q:
    raise SystemExit("no code in that address (did you press Cancel?)")

data = token_request({"grant_type": "authorization_code", "code": q["code"][0], "redirect_uri": REDIRECT})
save_refresh_token(data["refresh_token"])
print("OK, saved to", TOKEN_PATH)
