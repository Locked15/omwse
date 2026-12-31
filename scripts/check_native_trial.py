"""Cross-check observer evidence against the separate MyGUI trial trace."""
import argparse
import math
from pathlib import Path
import re


def require(condition, reason):
    if not condition:
        raise ValueError(reason)


def position(event):
    return tuple(float(event[key]) for key in ("x", "y", "z"))


def verify(engine, plugin, poor=False):
    require("Quitting peacefully" in engine and " E]" not in engine, "unclean engine log")
    events = []
    transitions = []
    for line in engine.splitlines():
        if "[OMWSE_TEST] " not in line:
            continue
        event = {}
        for token in line.split("[OMWSE_TEST] ", 1)[1].split():
            key, sep, value = token.partition("=")
            require(sep and key and key not in event and value, "malformed observation")
            event[key] = value
        if poor:
            require("paid" not in event, "payment in zero-balance trial")
        if event["phase"] == "mode":
            transitions.append((len(events), event["old"], event["new"], event["arg"]))
        else:
            events.append(event)
    phases = ["start", "route", "activate", "dialogue", "travel1", "cancel"]
    modes = [
        (3, "none", "Dialogue", "same"), (4, "Dialogue", "Travel", "same"),
        (5, "Travel", "Dialogue", "none"),
    ]
    if not poor:
        phases.extend(["travel2", "arrival"])
        modes.append((6, "Dialogue", "Travel", "same"))
    require([e["phase"] for e in events] == phases + ["done"],
            "incomplete, duplicate or out-of-order scene")
    # A paid trip can pop multiple modes during the fade. A refusal must stop at cancellation.
    require(transitions[:len(modes)] == modes, "wrong actor or mode sequence")
    for index, _, new, _ in transitions[len(modes):]:
        require(not poor and index >= 7 and new != "Travel", "unexpected extra travel transition")
    route, start = events[1:3]
    require((route["npc"], route["destination"], route["grid"]) ==
            ("darvame_hleran", "Balmora", "-3,-3"), "unexpected carrier or route")
    require(0 <= float(start["range"]) <= 180, "activation out of range")
    require(all(math.isfinite(v) for v in position(route)), "invalid route coordinates")
    if poor:
        require(route["initial"] == "0", "expected zero initial gold")
    gold = int(route["initial"]) + (0 if poor else 1000)
    departure = events[2:6 if poor else 7]
    for event in departure:
        require((event["cell"], event["grid"], int(event["gold"])) ==
                ("Seyda_Neen", "-2,-9", gold), "premature debit or movement")
    for event in departure[1:]:
        active = event["phase"] in ("dialogue", "cancel")
        require(event["same"] == "1" and event["bridge"] == str(int(active)),
                "lost dialogue identity")
        require(math.dist(position(events[3]), position(event)) <= 1.01, "moved before confirmation")
    lines = plugin.splitlines()
    require(any(re.fullmatch(r"dialogue options=[1-9]\d*", line) for line in lines), "missing live list")
    actions = [line for line in lines if not re.fullmatch(r"dialogue options=\d+|options applied 111", line)]
    expected = [
        "initialized", "trial armed", "field_attached", "sent preview", "reply preview",
        "trial hover_verified", "draft_inserted", "trial edited",
        "trial send", "sent ask", "reply ask", "dispatch travel",
    ]
    if poor:
        price = re.fullmatch(r"trial disabled price=([1-9][0-9]*)", actions[-2]) if len(actions) >= 2 else None
        require(price, "missing disabled offer or invalid fare")
        fare = int(price[1])
        expected.append(f"trial disabled price={fare}")
    else:
        end = events[7]
        require((end["cell"], end["grid"]) == (route["destination"], route["grid"]), "wrong cell")
        x, y, z = position(route)
        a, b, c = position(end)
        require(math.hypot(x-a, y-b) <= 128 and abs(z-c) <= 192, "missed route endpoint")
        fare = int(end["paid"])
        require(0 < fare <= gold and gold-int(end["gold"]) == fare, "incorrect gold delta")
        expected.extend([f"trial cancel price={fare}", "trial send", "sent ask", "reply ask",
                         "dispatch travel", f"trial confirm price={fare}"])
    require(actions == expected + ["shutdown"], "unexpected dispatch, incomplete plugin trace or changed fare")
    return fare


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("engine", type=Path)
    parser.add_argument("plugin", type=Path)
    parser.add_argument("--poor", action="store_true", help="Require a disabled fare and zero gold")
    args = parser.parse_args()
    try:
        fare = verify(args.engine.read_text(errors="replace"), args.plugin.read_text(encoding="ascii"),
                      poor=args.poor)
    except (OSError, ValueError, KeyError) as error:
        parser.error(str(error))
    if args.poor:
        print(f"Native trial: Balmora fare {fare} disabled, stayed in Seyda Neen with zero gold")
    else:
        print(f"Native trial: Seyda Neen -> Balmora, cancellation verified, paid {fare}")
