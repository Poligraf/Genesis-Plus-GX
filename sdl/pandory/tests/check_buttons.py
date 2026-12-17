#!/usr/bin/env python3
"""Host-native button test for the Pandory DX Genesis Plus GX front end (CLAUDE.md 8.7; playbook 8.7).

Usage: python3 -I check_buttons.py <host build with -DPANDORY_TEST>

It makes a small Mega Drive ROM (a 68000 loop that does nothing), starts the game with the cabinet keys scripted
(GPGX_TEST_KEYS: real SDL key events, cabinet scancodes, before the key map), and reads back, every frame, the menu
state and the pad bits the core is given. Checks:
  * every cabinet button of player 1 and player 2 gives exactly its pad bits while held, and nothing else;
  * Start (1 / 2) reaches the game only after the start filter's hold-back, and the other player gets nothing;
  * 1+2 opens the menu, the menu's Start is not passed to the game, and 1+2 again closes it;
  * the menu's Quit (Up wraps to Quit, A chooses) ends the program with exit code 0.
Exit status 0 only if every check passed and enough checks ran (an empty run is a fail).
"""
import os
import re
import subprocess
import sys
import tempfile

if len(sys.argv) != 2:
    sys.exit("usage: check_buttons.py <gpgx_test binary>")
BIN = os.path.abspath(sys.argv[1])

# SDL scancodes of the cabinet keys (playbook 8.1). Mega Drive pad bits from core/input_hw/input.h.
UP, DOWN, LEFT, RIGHT = 0x001, 0x002, 0x004, 0x008
B_BTN, C_BTN, A_BTN, START, Z_BTN, Y_BTN, X_BTN, MODE = 0x010, 0x020, 0x040, 0x080, 0x100, 0x200, 0x400, 0x800
P1 = [("up", 82, UP), ("down", 81, DOWN), ("left", 80, LEFT), ("right", 79, RIGHT),
      ("button 1 (A)", 4, A_BTN), ("button 2 (B)", 5, B_BTN), ("button 3 (C)", 6, C_BTN),
      ("button 4 (D)", 7, X_BTN), ("button 5 (E)", 8, Y_BTN), ("button 6 (F)", 9, Z_BTN),
      ("Select (I)", 12, MODE), ("Start 1 (key 1)", 30, START)]
P2 = [("up (PgUp)", 75, UP), ("down (PgDn)", 78, DOWN), ("left (Home)", 74, LEFT), ("right (End)", 77, RIGHT),
      ("button 1 (K)", 14, A_BTN), ("button 2 (L)", 15, B_BTN), ("button 3 (M)", 16, C_BTN),
      ("button 4 (N)", 17, X_BTN), ("button 5 (O)", 18, Y_BTN), ("button 6 (P)", 19, Z_BTN),
      ("Select (9)", 38, MODE), ("Start 2 (key 2)", 31, START)]
KEY_1, KEY_2, KEY_A = 30, 31, 4
HOLD, GAP, FIRST = 12, 12, 30   # ticks: a key is held 12 ticks (about 200 ms); each case takes 24 ticks


def ms(v):
    return int(v, 16)


steps = []      # (tick, scancode, down)
cases = []      # (name, tick of the press, player 0/1, expected bits)
t = FIRST
for player, table in ((0, P1), (1, P2)):
    for name, sc, bits in table:
        steps += [(t, sc, 1), (t + HOLD, sc, 0)]
        cases.append((name, t, player, bits))
        t += HOLD + GAP
# 1+2 opens the menu; the second chord closes it; then the menu's Quit
C = t
steps += [(C, KEY_1, 1), (C + 3, KEY_2, 1), (C + 20, KEY_1, 0), (C + 21, KEY_2, 0)]
steps += [(C + 40, KEY_1, 1), (C + 42, KEY_2, 1), (C + 60, KEY_1, 0), (C + 61, KEY_2, 0)]
# Select 1 (I) + Select 2 (9) together: the same menu chord (open, then close)
SC = C + 80
steps += [(SC, 12, 1), (SC + 3, 38, 1), (SC + 20, 12, 0), (SC + 21, 38, 0)]
steps += [(SC + 40, 12, 1), (SC + 42, 38, 1), (SC + 60, 12, 0), (SC + 61, 38, 0)]
Q = C + 130
steps += [(Q, KEY_1, 1), (Q + 3, KEY_2, 1), (Q + 20, KEY_1, 0), (Q + 21, KEY_2, 0)]
steps += [(Q + 30, 82, 1), (Q + 32, 82, 0)]          # Up: from Resume it wraps to Quit
steps += [(Q + 40, KEY_A, 1), (Q + 42, KEY_A, 0)]    # A chooses Quit
END = Q + 200
steps.sort()
script = ";".join("%d:%d:%s" % (tk, sc, "d" if dn else "u") for tk, sc, dn in steps)

# a fake Mega Drive ROM: header, reset vectors, then "bra.s *" (an endless loop the 68000 can run)
rom = bytearray(0x10000)
rom[0x100:0x110] = b"SEGA MEGA DRIVE "
rom[0x120:0x140] = b"TEST BUTTONS".ljust(32)
rom[0x000:0x004] = (0x00FF0000).to_bytes(4, "big")   # initial SP
rom[0x004:0x008] = (0x00000200).to_bytes(4, "big")   # reset PC
rom[0x200:0x202] = (0x60FE).to_bytes(2, "big")

work = tempfile.mkdtemp(prefix="gpgx_buttons_")
rom_path = os.path.join(work, "buttons.md")
with open(rom_path, "wb") as f:
    f.write(rom)

env = dict(os.environ)
env.update({"SDL_VIDEODRIVER": "dummy", "SDL_AUDIODRIVER": "disk", "SDL_DISKAUDIOFILE": "/dev/null",
            "GPGX_RENDER_THREAD": "0", "GPGX_TEST_KEYS": script, "GPGX_TEST_END": str(END),
            "HOME": work})
env.pop("GPGX_ROM_DIR", None)
try:
    run = subprocess.run([BIN, rom_path], cwd=work, env=env, capture_output=True, text=True, timeout=300)
except subprocess.TimeoutExpired:
    print("FAIL: the test program did not finish in 300 s")
    sys.exit(1)

# the state line of every tick: "T <tick> menu <0|1> sel <n> p1 <hex> p2 <hex>"
state = {}
timed_out = False
for line in run.stdout.splitlines():
    if line.startswith("T timeout"):
        timed_out = True
    m = re.match(r"^T (\d+) menu (\d) sel (\d+) p1 ([0-9a-f]{4}) p2 ([0-9a-f]{4})$", line)
    if m:
        state[int(m.group(1))] = (int(m.group(2)), int(m.group(3)), ms(m.group(4)), ms(m.group(5)))

results = []


def check(name, ok, detail=""):
    results.append(ok)
    print(("PASS " if ok else "FAIL ") + name + (("  (" + detail + ")") if detail and not ok else ""))


if not state:
    print("FAIL: no state lines from the program (exit %d). stderr tail:" % run.returncode)
    print(run.stderr[-800:])
    sys.exit(1)
check("program ran the whole script (no timeout)", not timed_out and run.returncode == 0,
      "exit %d%s" % (run.returncode, ", timed out" if timed_out else ""))

for name, t0, player, bits in cases:
    who = "P%d %s" % (player + 1, name)
    held = [state[k] for k in range(t0 + 8, t0 + HOLD) if k in state]
    idle = state.get(t0 - 1)
    if not held:
        check(who + ": state read", False, "no ticks")
        continue
    got = {h[2 + player] for h in held}
    check(who + ": pad bits while held are exactly 0x%03x" % bits, got == {bits}, "got %s" %
          ", ".join("0x%03x" % g for g in sorted(got)))
    check(who + ": the other player gets nothing while it is held",
          all(h[2 + (1 - player)] == 0 for h in held))
    check(who + ": nothing before the press", idle is not None and idle[2 + player] == 0)

# 1+2 chord: the menu opens, Start is not passed to the game, the second chord closes the menu
def at(k):
    return state.get(k, (None, None, None, None))

check("1+2 opens the menu", at(C + 12)[0] == 1)
check("Start 1 does not reach the game during the chord", all((state[k][2] & START) == 0 for k in range(C, C + 22) if k in state))
check("the menu stays open while 1 and 2 are not pressed", at(C + 30)[0] == 1)
check("1+2 again closes the menu", at(C + 50)[0] == 0)
check("Select 1+2 (I + 9) opens the menu", at(SC + 12)[0] == 1 and at(SC + 30)[0] == 1)
check("Select 1+2 again closes the menu", at(SC + 50)[0] == 0)
check("menu opens again for Quit", at(Q + 15)[0] == 1)
check("Up wraps to Quit (menu item 6)", at(Q + 36)[1] == 6, "sel %s" % at(Q + 36)[1])
check("the program ended by the menu's Quit (exit 0, before the guard tick)",
      run.returncode == 0 and not timed_out and max(state) < Q + 60, "exit %d, last tick %d" % (run.returncode, max(state)))

passed = sum(results)
print("buttons: %d checks, %d failed" % (len(results), len(results) - passed))
ok = len(results) >= 60 and passed == len(results)
if len(results) < 60:
    print("FAIL: too few checks ran")
sys.exit(0 if ok else 1)
