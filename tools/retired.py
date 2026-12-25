"""Versions of the game Pluckomp has stopped building, and how a launcher from before that gets past them.

The launcher that runs an update is the old one: it unpacks the new release and runs that release's recomp/gen.py and
tools/build_game.py for the game version it knows. The launchers up to 0.4.1 know 2.0.0 (the top-level fields of
installer/game.json). If these tools refused it, every update from there would fail and the player would never see the
new launcher, which explains the move to 2.0.1 and does it (installer/src/tasks.c). So for a launcher's build of 2.0.0
they do nothing, and the game that was built before is installed again with the new launcher.
"""

import os
import sys
from pathlib import Path

RETIRED = {'v327680': '2.0.0'}   # the extracted version's folder: its name
SUPPORTED = '2.0.1'


def retired(exefs):
    """The name of the retired version exefs (<work>/extract/<title id>/v<version>/exefs) belongs to, when a launcher
    runs the tool (it sets PLUCKOMP_TOOLCHAIN); else None."""
    if not exefs or not os.environ.get('PLUCKOMP_TOOLCHAIN'):
        return None
    return RETIRED.get(Path(exefs).resolve().parent.name)


def keep_built(name, exe):
    """For tools/build_game.py: exits, with 0 when the game built before is there."""
    if exe.is_file():
        print(f'Pikmin 4 {name} is no longer built; {exe.name} from before stays. The new launcher moves to {SUPPORTED}.')
        sys.exit(0)
    sys.exit(f'error: Pluckomp now supports only Pikmin 4 {SUPPORTED}, and the {name} game built before is gone. Unzip '
             f'the new release into a new folder, copy profile/ into it and install with the {SUPPORTED} update')
