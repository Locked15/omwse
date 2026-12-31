"""Generate one translation unit from the pinned SDK source without editing the checkout."""
import argparse
from pathlib import Path


def integrate(source):
    for anchor, replacement in (
        ('#include "MyGUI_Gui.h"', '#include "MyGUI_Gui.h"\nnamespace omwse { void start(); void stop(); }'),
        ('mIsInitialise = true;', 'mIsInitialise = true;\n\t\tomwse::start();'),
        ('BackwardCompatibility::shutdown();', 'omwse::stop();\n\t\tBackwardCompatibility::shutdown();'),
    ):
        if source.count(anchor) != 1:
            raise ValueError(f'Unexpected MyGUI 3.4.3 lifecycle anchor: {anchor}')
        source = source.replace(anchor, replacement)
    return source


if __name__ == '__main__':
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument('source', type=Path)
    parser.add_argument('output', type=Path)
    args = parser.parse_args()
    args.output.parent.mkdir(exist_ok=True, parents=True)
    args.output.write_text(integrate(args.source.read_text(encoding='utf-8')), encoding='utf-8')
