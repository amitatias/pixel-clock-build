import os
import datetime as dt
import urllib.request
from zoneinfo import ZoneInfo

import icalendar
import recurring_ical_events

TZ = ZoneInfo("Asia/Jerusalem")
LOOKAHEAD = dt.timedelta(days=2)  # how far ahead we look

def read_ical_url():
    path = os.path.expanduser("~/.pixelclock.env")
    with open(path) as f:
        for line in f:
            if line.startswith("ICAL_URL="):
                return line.split("=", 1)[1].strip()  # cut at the FIRST "=" only: the URL may contain "="
    raise SystemExit("ICAL_URL not found in ~/.pixelclock.env")

def fetch_calendar(url):
    with urllib.request.urlopen(url, timeout=10) as r:  # fail fast, try again later
        return icalendar.Calendar.from_ical(r.read())

def next_event(cal, now):
    best = None
    for e in recurring_ical_events.of(cal).between(now, now + LOOKAHEAD):
        start = e["DTSTART"].dt
        if not isinstance(start, dt.datetime):  # all-day event: a date, no time
            continue
        if start <= now:  # already started
            continue
        if best is None or start < best[0]:
            best = (start, str(e.get("SUMMARY", "")).strip())  # strip: a trailing space steals pixels
    return best

if __name__ == "__main__":
    now = dt.datetime.now(TZ)
    ev = next_event(fetch_calendar(read_ical_url()), now)
    if ev is None:
        print("FREE")
    else:
        start, title = ev
        mins = int((start - now).total_seconds() // 60)
        print(start.astimezone(TZ).strftime("%H:%M"), f"(in {mins} min)", title)
