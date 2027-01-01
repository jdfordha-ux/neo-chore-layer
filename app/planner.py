"""Feeding schedules: what is due, what is safe, and what the history suggests.

Pure functions, no clock and no storage. Times are local "YYYY-MM-DDTHH:MM" strings.

Rules this file keeps:
  * Learning only ever SUGGESTS. A person approves every change.
  * It never suggests a bigger portion. An animal finishing its food is not
    evidence that it needs more.
  * A missed meal is skipped and reported, never doubled up later.
"""
from collections import Counter
from datetime import date, datetime, time, timedelta
from math import isfinite
from statistics import median

DUE_WINDOW = timedelta(hours=2)
SAME_MEAL = timedelta(minutes=30)     # two people logging one feeding
DAYS = ["Mon", "Tue", "Wed", "Thu", "Fri", "Sat", "Sun"]


def ts(s): return datetime.fromisoformat(s)
def fmt(d): return d.isoformat(timespec="minutes")
def minutes(hhmm): t = time.fromisoformat(hhmm); return t.hour * 60 + t.minute
def hhmm(m): m = int(m) % 1440; return f"{m // 60:02d}:{m % 60:02d}"
def grams(x): return f"{x:g} g"


# ---------- schedules ----------
# rule = {"times": ["08:00", ...], "every_days": N, "anchor": "YYYY-MM-DD"}   every N days
#     or {"times": [...], "weekdays": [0, 2, 4]}                               Monday is 0

def feeds_on(rule, day):
    if rule.get("weekdays"):
        return day.weekday() in rule["weekdays"]
    return (day - date.fromisoformat(rule["anchor"])).days % rule["every_days"] == 0


def slots(rule, start, end):
    """Every scheduled moment with start <= moment <= end."""
    day = start.date()
    while day <= end.date():
        if feeds_on(rule, day):
            for t in sorted(rule["times"]):
                s = datetime.combine(day, time.fromisoformat(t))
                if start <= s <= end:
                    yield s
        day += timedelta(days=1)


def next_slot(rule, after):
    return next(slots(rule, after, after + timedelta(days=63)), None)


def describe(rule):
    times = " and ".join(rule["times"]) if len(rule["times"]) < 3 else ", ".join(rule["times"])
    if rule.get("weekdays"):
        return f"{', '.join(DAYS[d] for d in rule['weekdays'])} at {times}"
    n = rule["every_days"]
    return ("Every day" if n == 1 else f"Every {n} days") + f" at {times}"


def smallest_gap_hours(rule):
    start = datetime(2024, 1, 1)
    s = list(slots(rule, start, start + timedelta(days=130)))
    return min((b - a).total_seconds() / 3600 for a, b in zip(s, s[1:]))


def default_limits(rule, portion):
    """Starting safety limits for a schedule. The owner can change them."""
    return {"max_portion": portion, "max_per_day": len(rule["times"]),
            "min_gap_hours": round(smallest_gap_hours(rule) * 0.6, 1)}


def check(animal):
    """Plain-language problems with an animal's settings. Empty means fine."""
    out, rule, lim = [], animal.get("rule"), animal.get("limits")
    if not str(animal.get("name") or "").strip():
        out.append("Give it a name.")
    if animal.get("station") not in ("bowl", "tank"):
        out.append("Choose a bowl or a tank.")
    p = animal.get("portion")
    if p is not None and not (_num(p) and 0 < p <= 5000):
        out.append("The portion has to be a number of grams above zero.")
        return out
    if animal.get("station") == "bowl" and p is not None and p < 20:
        out.append("Bowl portions under 20 g are too small for the scale to confirm.")
    if not rule:
        return out
    try:
        ok = bool(rule["times"]) and len(rule["times"]) <= 12 and all(len(t) == 5 and minutes(t) >= 0 for t in rule["times"])
        ok = ok and len(set(rule["times"])) == len(rule["times"])
        if rule.get("weekdays"):
            ok = ok and all(type(d) is int and 0 <= d <= 6 for d in rule["weekdays"])
        else:
            ok = ok and type(rule["every_days"]) is int and 1 <= rule["every_days"] <= 60
            date.fromisoformat(rule["anchor"])
    except (KeyError, TypeError, ValueError):
        ok = False
    if not ok:
        return out + ["The schedule needs at least one time and a valid set of days."]
    if p is None:
        return out + ["Set the portion before using a schedule."]
    if not lim or not all(_num(lim.get(k)) and lim[k] > 0 for k in ("max_portion", "max_per_day", "min_gap_hours")):
        return out + ["Safety limits have to be numbers above zero."]
    if p > lim["max_portion"]:
        out.append("The portion is above the largest portion you allow.")
    if len(rule["times"]) > lim["max_per_day"]:
        out.append("The schedule has more feedings a day than you allow.")
    if smallest_gap_hours(rule) < lim["min_gap_hours"]:
        out.append("Two scheduled feedings are closer together than you allow.")
    return out


def _num(x): return type(x) in (int, float) and isfinite(x)


# ---------- is it safe to feed right now? ----------

def why_not(animal, feedings, now):
    """Reason not to feed now, or None. `feedings` are this animal's, oldest first.
    Feedings that only MIGHT have happened count as if they did."""
    lim = animal.get("limits")
    if not lim or animal.get("portion") is None:
        return "no schedule has been approved yet"
    if animal["portion"] > lim["max_portion"]:
        return "the portion is above your limit"
    past = [f for f in feedings if ts(f["at"]) <= now + timedelta(minutes=5)]
    if past:
        ago = (now - ts(past[-1]["at"])).total_seconds() / 3600
        if ago < lim["min_gap_hours"]:
            return f"it was fed {_ago(ago)} ago, and you set at least {lim['min_gap_hours']:g} hours between feedings"
    if sum(ts(f["at"]).date() == now.date() for f in past) >= lim["max_per_day"]:
        return "it has already had today's maximum number of feedings"
    return None


def _ago(h):
    m = round(h * 60)
    return "moments" if m < 2 else f"{m} minutes" if m < 90 else f"{round(h)} hours"


def pending(animal, handled, now):
    """Scheduled moments not dealt with yet: (due now or None, [missed ones])."""
    if not animal.get("rule"):
        return None, []
    start = max(ts(animal["since"]), now - timedelta(days=14))
    due, missed = None, []
    for s in slots(animal["rule"], start, now):
        if meal_id(animal, s) in handled:
            continue
        if now - s <= DUE_WINDOW:
            due = s
        else:
            missed.append(s)
    return due, missed


def meal_id(animal, slot): return f"{animal['id']} {fmt(slot)}"


# ---------- learning ----------

def learn(feedings, now):
    """Finds the schedule a person is already keeping.
    Returns {"rule", "portion", "why"} or {"need": what is missing}."""
    merged = []
    for f in sorted(feedings, key=lambda f: f["at"]):
        if not merged or ts(f["at"]) - ts(merged[-1]["at"]) > SAME_MEAL:
            merged.append(f)
    by_day = {}
    for f in merged:
        by_day.setdefault(ts(f["at"]).date(), []).append(f)
    today = by_day.get(now.date())
    if today and len(by_day) > 1:  # today may not be finished
        typical = Counter(len(v) for d, v in by_day.items() if d != now.date()).most_common(1)[0][0]
        if len(today) < typical:
            del by_day[now.date()]
    days = sorted(by_day)
    if len(days) < 4:
        return {"need": f"Log feedings on {4 - len(days)} more day{'s' * (len(days) != 3)}."}
    span = (days[-1] - days[0]).days
    if span < 7:
        return {"need": "Keep logging until it covers a full week, weekend included."}

    per_day = Counter(len(v) for v in by_day.values())
    k, n = per_day.most_common(1)[0]
    if n / len(days) < 0.7:
        return {"need": "The number of feedings a day keeps changing. Keep logging."}
    full = [by_day[d] for d in days if len(by_day[d]) == k]
    times = []
    for i in range(k):
        mins = [ts(v[i]["at"]).hour * 60 + ts(v[i]["at"]).minute for v in full]
        mid = median(mins)
        if sum(abs(m - mid) <= 120 for m in mins) / len(mins) < 0.7:
            return {"need": "Feeding times vary by more than two hours. Keep logging."}
        times.append(hhmm(min(1435, 5 * round(mid / 5))))

    rule = None
    if span >= 13:  # two weeks: enough to tell "Mon, Wed, Fri" from "every 2 days"
        seen, fed = Counter(), Counter(d.weekday() for d in days)
        for i in range(span + 1):
            seen[(days[0] + timedelta(days=i)).weekday()] += 1
        share = {w: fed[w] / seen[w] for w in range(7)}
        chosen = [w for w in range(7) if share[w] >= 0.75]
        if chosen and len(chosen) < 7 and all(share[w] <= 0.25 for w in range(7) if w not in chosen):
            rule = {"times": times, "weekdays": chosen}
    if rule is None:
        gaps = [(b - a).days for a, b in zip(days, days[1:])]
        gap, n = Counter(gaps).most_common(1)[0]
        if n / len(gaps) >= 0.9:
            rule = {"times": times, "every_days": gap, "anchor": days[-1].isoformat()}
    if rule is None:
        return {"need": "No steady pattern in the days yet. Two full weeks usually settles it."
                if span < 13 else "The days don't follow a steady pattern. You can set the schedule yourself."}
    amounts = [f["grams"] for v in by_day.values() for f in v if f.get("grams")]
    return {"rule": rule, "portion": round(median(amounts), 1) if amounts else None,
            "why": f"Based on {len(merged)} feedings over {span + 1} days."}


def suggest(animal, feedings, now):
    """One suggestion for the owner, or None. `feedings` are this animal's."""
    people = [f for f in feedings if f["by"] == "person" and now - ts(f["at"]) <= timedelta(days=42)]
    if not animal.get("rule"):
        found = learn(people, now)
        if "need" in found:
            return {"kind": "learning", "text": found["need"]}
        portion = found["portion"] or animal.get("portion")
        return _offer("schedule", found["rule"], portion,
                      f"You seem to feed {animal['name']} {_lower(describe(found['rule']))}"
                      + (f", about {grams(portion)} each time. " if portion else ". ") + found["why"])

    since = ts(animal["since"])
    rated = [f for f in feedings if f.get("eaten") and ts(f["at"]) >= since][-5:]
    if len(rated) >= 2 and all(f["eaten"] == "none" for f in rated[-2:]):
        return {"kind": "warning", "text": f"{animal['name']} left its last two meals untouched. "
                "That can be a sign of illness, so check on it before changing the schedule."}
    if sum(f["eaten"] != "all" for f in rated) >= 3:
        less = float(f"{animal['portion'] * 0.85:.2g}")
        smallest = 20 if animal["station"] == "bowl" else 0
        if smallest <= less < animal["portion"]:
            return _offer("portion", animal["rule"], less,
                          f"{animal['name']} left food {sum(f['eaten'] != 'all' for f in rated)} of the last {len(rated)} times. "
                          f"Try {grams(less)} instead of {grams(animal['portion'])}?")

    recent = learn([f for f in people if ts(f["at"]) >= since], now)
    if "rule" in recent and _differs(animal["rule"], recent["rule"]):
        return _offer("schedule", recent["rule"], animal["portion"],
                      f"Lately you've fed {animal['name']} {_lower(describe(recent['rule']))}, "
                      f"not {_lower(describe(animal['rule']))}. Update the schedule?")
    return None


def _lower(s): return s if s[:3] in DAYS else s[0].lower() + s[1:]


def _offer(kind, rule, portion, text):
    days = rule.get("weekdays") or rule["every_days"]
    return {"kind": kind, "rule": rule, "portion": portion, "text": text,
            "key": f"{kind} {days} {rule['times']} {portion}"}


def _differs(a, b):
    if len(a["times"]) != len(b["times"]) or a.get("weekdays") != b.get("weekdays"):
        return True
    if a.get("every_days") != b.get("every_days"):
        return True
    return any(abs(minutes(x) - minutes(y)) >= 45 for x, y in zip(sorted(a["times"]), sorted(b["times"])))
