# Verified chores for a home humanoid

Task logic that assigns a chore to a robot, then checks with separate sensors
that it was done correctly and safely. C++17, no dependencies.

**Status: simulation only.** It has never run on a robot. The `Robot` interface
in `include/chores/ports.hpp` is a guess at a thin adapter over the 1X NEO SDK,
written without access to the SDK. The simulator is a simple 2-D model of our
own; its results test the decision logic, not how NEO walks, grips or sees.

## Chores

| Chore | What it does | How it checks |
|---|---|---|
| `DoorTask` | Opens a door for the dogs, waits, closes it | Collar tags and a doorway beam must both say every pet is in. Door sensor confirms it shut; home alarm double-checks |
| `BowlTask` | Tips one pre-measured cup into a bowl or any aquarium | Bowl: scale. Aquarium: camera sees no old food before, and an empty cup after. A saved ledger prevents a second serving, even after a crash |
| `LitterTask` | Looks at each litter box and reports | Fresh photo of the right box. Unclear means "please look", never "clean" |

Rules they all share:
- NEO pauses when a pet is within 1 m, or when a camera goes quiet. It pauses
  in balance and does not use the emergency stop, which could drop it on a pet.
- If sensors disagree, NEO leaves things as they are and alerts a person.
- The alarm is read-only. NEO won't open a door while it's armed, and never
  arms or disarms it.

## Feeding app

A phone-friendly page that decides who gets fed, when, and by whom. Works for
any animal or tank. Python 3.9+, nothing to install.

```bash
python3 app/server.py          # add --lan to open it from a phone on your Wi-Fi
```

- **Set a schedule**, or choose "Learn it from me" and tap "I fed them" each
  time. After one to two weeks it suggests the pattern it sees: several times a
  day, every few days, or certain weekdays.
- **Learning only suggests.** You approve each change. It can suggest less food
  when there are leftovers, but never a bigger portion. Two untouched meals in a
  row bring up a health warning instead.
- **NEO earns independence.** Each animal starts with reminders or one-tap
  approval. Automatic feeding unlocks after 3 confirmed, approved feedings.
- **No double meals.** It counts feedings by people too, enforces a daily
  maximum and minimum gap, and never makes up a missed meal. If NEO's answer is
  unclear, it assumes the food went out.

The app calls `build/feed_once` for each meal, which drives the simulator today.

## Try it

```bash
cmake -S . -B build && cmake --build build -j
./build/demo door        # also: bolt, stuck-tag, bowl, litter; add --json for the log record
./build/scenarios        # 37 named situations
./build/fuzz             # random homes with random faults
python3 app/test_app.py   # schedule learning, limits and server
python3 tools/mutation_check.py   # removes each safeguard, confirms a test fails
```

## Results

`fuzz 20000`. Safety is judged on the simulator's true state, not on what the
controller believes. "Unsafe" includes claiming a success that isn't true.

| Situation | Faults | Success | Asked for help | Unsafe |
|---|---|---|---|---|
| Patio door, 1-3 dogs | 0 | 89.8% | 10.2% | 0 |
| Patio door, 1-3 dogs | 1 | 41.4% | 58.5% | 0 |
| Patio door, 1-3 dogs | 2 | 21.4% | 78.6% | 93 (not enforced) |
| Patio door, dogs plus 4 cats, all tagged | 0 | 79.6% | 20.4% | 0 |
| Patio door, dogs plus 4 cats, all tagged | 1 | 25.2% | 74.7% | 0 |
| Patio door, dogs plus 4 cats, all tagged | 2 | 9.4% | 90.6% | 123 (not enforced) |
| Patio door, dogs plus 4 cats, cats NOT tagged | 0 | 45.3% | 54.7% | 0 |
| Patio door, dogs plus 4 cats, cats NOT tagged | 1 | 16.1% | 83.9% | 3 (not enforced) |
| Patio door, dogs plus 4 cats, cats NOT tagged | 2 | 6.7% | 93.2% | 114 (not enforced) |
| Bowl, dogs plus 4 cats | 0 | 56.7% | 43.3% | 0 |
| Bowl, dogs plus 4 cats | 1 | 29.4% | 70.6% | 0 |
| Bowl, dogs plus 4 cats | 2 | 16.6% | 83.4% | 142 (not enforced) |

A frozen alarm feed also set off the siren in a few single-fault runs; that is a
known limit, counted separately.

Read the success column with care: it depends on how restless the simulated
pets are, which is invented. The unsafe column is the one the tests enforce.

## Known limits

- **Two failures at once can get past it.** Both cameras failing is the most
  common case.
- **Untagged pets lose the second check.** If the beam also fails, an untagged
  cat can be shut out.
- **Crowding stops it.** NEO won't move at all near a pet, not even away from
  it. Feeding works best with pets out of the room.
- **A frozen alarm feed can't be detected** before opening the door, so arming
  the alarm at that moment could set it off.
- **Link loss assumes the robot stops itself.** That needs confirming with 1X.
- Leaving the door open on failure suits dogs in a fenced yard. Indoor cats
  need to be shut away from the door first.
- The app has no phone notifications yet: you see alerts when you open it. It has
  to keep running on a computer at home. Its Wi-Fi link is not encrypted, so
  don't open it to the internet.
- Collar-tag accuracy on either side of a door is assumed, not measured.
