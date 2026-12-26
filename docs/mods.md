# Mods

Pluckomp can load mods that change *Pikmin 4*'s files: models, textures, text, sounds, levels and tables. They are the
same mods the Switch version takes, on a console or in an emulator. Mods that change the game's code do not work yet.

> [!NOTE]
> Mod support is new. Besides small test mods, two published ones have been run, a font and a translation, and only as
> far as the title screen. If a mod does not work, please open an issue and name it.

Pluckomp has no mods to offer and links to none. Get them from the people who made them.

## Adding a mod

Open **Mods** in the launcher, then either

- press **Add file** for a `.zip` (or a `.pak` with its `.utoc` and `.ucas` beside it), or **Add folder**, or
- drop the `.zip` or the folder on the window.

The launcher copies it into `mods/`, one folder for each mod. You can also put the folder there yourself
(**Open mods folder**). Archives of other kinds (`.7z`, `.rar`) have to be unpacked first. To remove a mod, delete its
folder.

A new mod is on, and at the top of the list. Changes apply the next time you press **Play**; the page is locked while
the game runs.

- The switch at the right turns one mod on or off, the one at the top all of them.
- The arrows at the left move a mod. **When two mods change the same thing, the higher one wins.** The page says which
  mods overlap and in how many files.
- With the keyboard or a gamepad: up and down pick a mod, Enter or A switches it, Q and E or the shoulder buttons move
  it.

## What a mod folder may look like

Any of these, also inside one more folder:

```
mods/My mod/romfs/Carrot4/Content/Paks/~mods/MyMod_P.pak, .utoc, .ucas
mods/My mod/contents/0100B7C00933A000/romfs/...
mods/My mod/atmosphere/contents/0100B7C00933A000/romfs/...
mods/My mod/0100B7C00933A000/romfs/...
mods/My mod/MyMod_P.pak, .utoc, .ucas
```

All `.pak` files in a mod's folder are loaded. If an archive holds several variants to choose from, keep only the one
you want.

## Why a mod is off

The page gives the reason, and so does the game's log (`game/logs/pluckomp.log`, lines that start with `mods:`). A mod
that cannot be used never keeps the game from starting.

| The page says | What it means |
|---|---|
| It changes the game's code | It has an `exefs` folder, an `.ips` or a `.pchtxt`. Not supported yet. |
| It is made for another game | Its title ID is not that of *Pikmin 4*. |
| ... is missing | A `.utoc` and a `.ucas` belong together, and both need their `.pak`. |
| ... is made for a newer Unreal Engine | It was packed in a format that the game's engine, 4.26, cannot read. |
| ... is encrypted, ... is compressed with Oodle | The game has no key for it, or no such decompressor. |
| ... is damaged or cut short | Download it again. |
| It has no romfs folder and no .pak files | Nothing in it is a mod for this game, or it is still packed in an inner archive. |

## Saves

All mods share your one save. A mod may leave things in it that the game without the mod does not know, so before the
first start with other mods than last time the save is copied to `profile/save-mods/<date and time>/` (UTC). That
also happens when you turn all mods off again. The very first copy, from before any mod, is always kept, and the
newest five of the others. If the copy fails, for example on a full disk, that run goes without mods and the log says so.

To go back to a copy: close the game, turn off the mods that were not in use then, and replace the folder in
`profile/save/` with the one of the same name in the copy.

## Limits

- Two mods that change the same file do not merge; the higher one wins that file whole.
- Overlaps are only listed for loose files and for assets in `.utoc` containers, not for what is inside plain `.pak`
  files (text, sounds, movies). The higher mod still wins there.
- Loose files work only where the game reads loose files. A file that lives in the game's own `.pak` has to be packed
  into a `.pak` to be replaced.
- Mods have to be made for the Switch version. Assets cooked for PC do not load.
- A mod that replaces the game's own `Carrot4-Switch` files whole must be made for version 2.0.1.

## For developers

`--mods DIR` names the mods folder and `--no-mods` turns all of them off for one run; without `--mods` the game never
looks for any. `profile/mods.txt` holds the list: a line `mods = on` or `mods = off`, then `+ name` or `- name` for
each mod, the top one first. How it works: [architecture.md](architecture.md), Mods. Tests:
[building.md](building.md), Mods.
