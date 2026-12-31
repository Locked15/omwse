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


def verify(engine, plugin):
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
        if event["phase"] == "mode":
            transitions.append((event["old"], event["new"], event["arg"]))
        else:
            events.append(event)
    require([e["phase"] for e in events] == [
        "start", "route", "activate", "dialogue", "travel1", "cancel", "travel2", "arrival", "done"
    ], "incomplete, duplicate or out-of-order scene")
    require(transitions[:4] == [
        ("none", "Dialogue", "same"), ("Dialogue", "Travel", "same"),
        ("Travel", "Dialogue", "none"), ("Dialogue", "Travel", "same"),
    ], "wrong actor or mode sequence")
    route, start, end = events[1], events[2], events[7]
    require((route["npc"], route["destination"], route["grid"]) ==
            ("darvame_hleran", "Balmora", "-3,-3"), "unexpected carrier or route")
    require(0 <= float(start["range"]) <= 180, "activation out of range")
    gold = int(route["initial"]) + 1000
    for event in events[2:7]:
        require((event["cell"], event["grid"], int(event["gold"])) ==
                ("Seyda_Neen", "-2,-9", gold), "premature debit or movement")
    for event in events[3:7]:
        active = event["phase"] in ("dialogue", "cancel")
        require(event["same"] == "1" and event["bridge"] == str(int(active)),
                "lost dialogue identity")
        require(math.dist(position(events[3]), position(event)) <= 1.01, "moved before confirmation")
    require((end["cell"], end["grid"]) == (route["destination"], route["grid"]), "wrong cell")
    x, y, z = position(route)
    a, b, c = position(end)
    require(math.hypot(x-a, y-b) <= 128 and abs(z-c) <= 192, "missed route endpoint")

    paid = int(end["paid"])
    require(0 < paid <= gold and gold-int(end["gold"]) == paid, "incorrect gold delta")
    lines = plugin.splitlines()
    require(any(re.fullmatch(r"dialogue options=[1-9]\d*", line) for line in lines), "missing live list")
    actions = [line for line in lines if not re.fullmatch(r"dialogue options=\d+", line)]
    require(actions == [
        "initialized", "trial armed", "field_attached", "sent preview", "reply preview",
        "trial hover_verified", "draft_inserted", "trial edited",
        "trial send", "sent ask", "reply ask", "dispatch travel", f"trial cancel price={paid}",
        "trial send", "sent ask", "reply ask", "dispatch travel", f"trial confirm price={paid}", "shutdown"
    ], "unexpected dispatch, incomplete plugin trace or changed fare")
    return paid


if __name__ == "__main__":
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument("engine", type=Path)
    parser.add_argument("plugin", type=Path)
    args = parser.parse_args()
    try:
        fare = verify(args.engine.read_text(errors="replace"), args.plugin.read_text(encoding="ascii"))
    except (OSError, ValueError, KeyError) as error:
        parser.error(str(error))
    print(f"Native trial: Seyda Neen -> Balmora, cancellation verified, paid {fare}")
