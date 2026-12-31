# Pixel Clock

A calm desk clock on a 64×64 LED panel, by Amit Atias.
The story behind it and the step-by-step guide (in Hebrew): https://madebyunlike.com/works/pixel-clock/

> Every glance at the clock is a glance not at the phone.

It shows the time and only what helps you right now: the next change in the weather,
your next calendar event, a running timer, the song that is playing. Everything else stays quiet.
Three mechanical keys on top, no app to open.

---

## Features

| Feature | What you see |
|---|---|
| **Clock** | Large time + date, synced by NTP (Israel time zone). No time yet → `--:--`. |
| **Weather** | Animated icon + temperature (Open-Meteo, no API key). Real moon phase at night, fog, snow. No internet → cloud-X icon. |
| **Rain alert** | The *next change* only: "RAIN IN 30M" or "RAIN AT 19:30". Pops for 5 min when detected, and again 20 min before. |
| **Calendar alerts** | Next event from your calendar (via the brain). Pops for 1 min at T-2h, T-1h and T-10 min (the last one in Volt green). |
| **Time budget** | One counter for focus and breaks. Start at 00:00 = stopwatch; set a target in ±5 min steps = timer. Max 60 min, then a "done" animation. Runs in the background. |
| **Passion igniter** | 14:30 on Sun / Mon / Wed / Thu: a 10 s MTCA logo animation to get you started. Skipped if a timer runs or an event is within 30 min. Any key dismisses. |
| **Spotify now playing** | Home row shows the song; its own screen shows song, album and a progress bar. Volt = pause / play. |
| **Auto night mode** | 22:00 → 07:00 the clock turns to a dim red theme by itself. The web switch overrides it until the next 22:00 / 07:00. |
| **Boot animation** | MTCA mark builds and jumps while WiFi + time connect (25 s cap). |

**Home screen priority** (*momentary beats ongoing*):
top row = calendar alert > running timer > date; bottom row = rain alert > Spotify > weather.
Full screen = timer done > passion igniter. Night mode overrides colours everywhere.

---

## Hardware

- **ESP32** dev board (WROOM-32)
- **64×64 HUB75 RGB LED panel** (P2.5, 160×160 mm: the enclosure fits only this size), 5 V supply that can give 3–4 A
- **3 MX mechanical switches** + keycaps (the middle one painted Volt green)
- 3D printed enclosure, see [`enclosure/`](enclosure)

### Wiring

HUB75 panel → ESP32 (order as in `pins[]` in the sketch):

| R1 | G1 | B1 | R2 | G2 | B2 | A | B | C | D | E | LAT | OE | CLK |
|---|---|---|---|---|---|---|---|---|---|---|---|---|---|
| 25 | 26 | 27 | 14 | 12 | 13 | 23 | 19 | 5 | 17 | 18 | 4 | 15 | 16 |

The panel's GND pins go to GND on the ESP32.

Keys: one leg to the GPIO, the other to GND (one shared, daisy-chained GND wire). Internal pull-ups, no resistors.

| Key | GPIO |
|---|---|
| Left | 33 |
| Volt (middle) | 32 |
| Right | 21 |
| BOOT button on the board | 0 (spare Volt, for testing) |

### Enclosure

| File | What |
|---|---|
| `enclosure/v1/clock_shell.stl` | Front shell that holds the panel |
| `enclosure/back_cap_v2.stl` | Back cap with 3 MX holes (14.5 mm) in the top wall, 3 mm wire slots between them, USB-A cable hole in the back |
| `enclosure/mx_test_coupon.stl` | Print this first: 14.1 / 14.3 / 14.5 mm holes to check your printer's fit |
| `enclosure/back_cap_v2.py` | The script that generates the back cap |

---

## Keys

Three keys only. Left / Right move between screens; Volt is the action key.

Screens are a ring: **Home → Time budget → Spotify → Home**.

| | Short press | Long press (0.8 s) |
|---|---|---|
| **Left** | Previous screen | – |
| **Volt** | Depends on the screen (below). Fires on release. | Home, from anywhere |
| **Right** | Next screen. Fires on release. | Reset the time budget (only when paused) |

- **Home:** Volt does nothing.
- **Time budget:** Volt "grabs" the counter → Left −5 min, Right +5 min, Volt start. 5 s with no key lets go and keeps the value.
  Running: Volt pauses. Paused: Volt resumes, long Right resets.
- **Spotify:** Volt = pause / play.
- An overlay (message, timer done, igniter) is closed by any key first.

---

## The brain (any computer with Python, optional)

The ESP32 cannot read a private calendar or talk to Spotify's OAuth, so a small Python server
on a computer that stays on, on the same network, does it for the clock. The clock asks it over plain HTTP:

| Endpoint | Used for |
|---|---|
| `GET /next` | Next timed event in the coming 2 days: `{"free":false,"title":"...","start":<epoch>}` (cached 5 min) |
| `GET /spotify` | What is playing now (cached 3 s) |
| `POST /spotify/toggle` | Pause / play |

Any computer that runs Python 3 works: Mac, Linux, Raspberry Pi or Windows. Mine is a Mac mini.
Set its address in `BRAIN_HOST` (`pixel_clock/settings.h`), e.g. `http://192.168.1.50:8765` or `http://your-computer.local:8765`.
If the brain is down, the clock keeps working: the event row and Spotify just stay hidden.

### Secrets stay out of the repo

All secrets live in your home folder, never in git:

| File | Contents |
|---|---|
| `~/.pixelclock.env` | `ICAL_URL=...` (the calendar's secret iCal address), `SPOTIFY_CLIENT_ID=...`, `SPOTIFY_CLIENT_SECRET=...` |
| `~/.pixelclock-spotify.json` | Spotify refresh token, written by `spotify_auth.py` with `chmod 600` |
| `pixel_clock/secrets.h` (git-ignored) | WiFi name + password, OTA password |

Run `chmod 600 ~/.pixelclock.env` after you create it.

### Setup

```bash
git clone https://github.com/amitatias/pixel-clock-build ~/projects/pixel-clock-build
cd ~/projects/pixel-clock-build/brain
python3 -m venv .venv
.venv/bin/pip install -r requirements.txt

# 1. calendar: put ICAL_URL=... in ~/.pixelclock.env, then check:
.venv/bin/python next_event.py        # prints the next event, or FREE

# 2. Spotify (Premium needed for pause/play):
#    create an app at developer.spotify.com, redirect URI http://127.0.0.1:8888/callback,
#    put SPOTIFY_CLIENT_ID / SPOTIFY_CLIENT_SECRET in ~/.pixelclock.env, then once:
.venv/bin/python spotify_auth.py

# 3. try the server by hand
.venv/bin/python server.py            # then open http://localhost:8765/next
```

### Keep it running

On Windows the commands above use `.venv\Scripts\python` instead of `.venv/bin/python`.
To start the server by itself, use what your system has: a `systemd` service on Linux and Raspberry Pi, Task Scheduler on Windows, or `launchd` on a Mac, as below.

**Mac (launchd)**

`brain/com.mtca.brain.plist` starts the server at login and restarts it if it crashes.
Replace `YOUR-NAME` in its paths with your Mac user name, and fix the folder if your clone lives elsewhere.

```bash
cp brain/com.mtca.brain.plist ~/Library/LaunchAgents/
launchctl load ~/Library/LaunchAgents/com.mtca.brain.plist
tail -f ~/Library/Logs/mtca-brain.log     # "brain listening on port 8765"
```

After you pull new brain code: `launchctl kickstart -k gui/$(id -u)/com.mtca.brain`.

---

## Build and flash

1. **Arduino IDE 2** + ESP32 board package (Espressif). Board: *ESP32 Dev Module*.
2. Libraries (Library Manager):
   - *ESP32 HUB75 LED MATRIX PANEL DMA Display* (mrfaptastic) + *Adafruit GFX Library*
   - *ArduinoJson*
   Known to work: ESP32 package 3.3.12, HUB75 DMA Display 3.1.3, Adafruit GFX 2.0.1 (BusIO 1.17.4), ArduinoJson 7.4.3.

   *Tools → Partition Scheme*: *Minimal SPIFFS (1.9MB APP with OTA)*.
3. In the `pixel_clock` folder, copy `secrets.example.h` to `secrets.h` and fill in your WiFi and an OTA password.
4. Set your location in `settings.h`.
5. Open `pixel_clock/pixel_clock.ino` and upload over USB.
   Never connect USB and VIN at the same time: unplug the VIN wire first.
6. Later uploads can go over WiFi: *Tools → Port → pixelclock* (OTA, asks for the OTA password).

Not in Israel? Also change `TZ_ISRAEL` in the sketch and `TZ` in `brain/next_event.py`.

---

## Web page

Open the clock's IP address in a browser (find it in your router, or try `http://pixelclock.local`).
The page has the 3 keys, brightness, night mode, animations on/off, a message box and a restart button.

Handy URLs for testing:

| URL | Does |
|---|---|
| `/notify?text=HELLO` | Scroll a message |
| `/night?on=1` / `on=0` | Night mode on / off (until the next 22:00 / 07:00) |
| `/key?k=left\|volt\|right\|hold\|holdright` | Press a key from the browser |
| `/rainfake?i=N` | Fake rain in slot N, to test the rain alert |
| `/ignite?in=N` | Run the passion igniter in N minutes |
| `/weather`, `/event`, `/spotify`, `/state` | What the clock knows right now |

---

## Repo map

```
pixel_clock/              the Arduino sketch
  pixel_clock.ino         the whole clock: screens, keys, weather, calendar, budget, Spotify, web page
  settings.h              your location and the brain's address
  secrets.example.h       template for secrets.h (git-ignored)
  page.h                  the web page (HTML)
  boot.h                  boot animation
  icons.h, icons_v2.h     weather + moon animations (drawn in Piskel)
  calendar.h, hourglass.h, spotify_icon.h   small icons
brain/                    Python server for calendar + Spotify (optional)
enclosure/                STL files for the case
```

---

Made by Amit Atias · [madebyunlike.com](https://madebyunlike.com) · [MIT license](LICENSE)
