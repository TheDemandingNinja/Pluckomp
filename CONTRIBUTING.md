# Contributing

## The one hard rule

Nothing that came out of the game goes into the repository: no game files, keys, extracted data, recompiled C,
compiled binaries, shaders, shader caches, fonts, audio, movies or Unreal `.pak` / `.utoc` / `.ucas` / `.uasset`
files. Not in commits, not in issues, not in pull requests. Only information *about* the game goes in: addresses,
hashes, patch code we wrote, shader identifiers.

Two checks enforce this:

- CI runs `tools/check_content.py` on every push and pull request.
- The same check runs before each local commit once you enable the hook:

  ```
  git config core.hooksPath .githooks
  ```

Everything extracted or generated goes under `build/` or `generated/`, and every file the code generator emits carries
the marker defined as `GENERATED_MARKER` in `tools/check_content.py`. Run `python tools/check_content.py --staged`
before you commit.

## Code

- Generated C is never edited by hand: change the generator (`recomp/`).
- Copy only MIT, BSD, ISC, zlib or Apache-2.0 code, keep its header, and add a row to `THIRD_PARTY_NOTICES.md`. GPL
  code (yuzu, suyu and others) may be read for behaviour, never copied.
- Comments say what the code does and why. Cite our code by file plus function, upstream code by project, file and
  function.
- Code, comments, docs and commit messages are in English. Commit messages are plain sentences without type prefixes.

## Issues

Use the issue templates. Attach logs whole; never attach game files, keys, firmware or builds. Issues that do are
closed.

## Pull requests

- Target `dev` once it exists; `main` until then.
- Fill in the pull request template: the problem, the change, where it reproduces, proof, and the checks you ran.
- One change per pull request.
