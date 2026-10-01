# king_audio_engine

An audio engine plugin for NVGT: **FMOD Core** for mixing and effects, **Steam
Audio** for binaural 3D, an **embedded Opus** codec for voice, and encrypted
asset packs.

## What is here

| Path | What it is |
|------|------------|
| `lib/` | the three DLLs you need to ship |
| `sound_pool.nvgt` | the high-level slot manager most games talk to |
| `king_audio_engine_EN.html` | the guide, English, with a clickable contents list |
| `king_audio_engine_TR.html` | the guide, Turkish / Türkçe rehber |
| `king_audio_engine_EN.md` / `_TR.md` | the same guides in markdown, which is what you edit |
| `tests/` | sixteen scripts, 398 assertions, one per area of the engine |
| `tests/net/` | a voice relay server and client, runnable over a real connection |
| `demo/playground.nvgt` | an interactive playground: walk around and hear every setting |
| `tools/build_html.py` | rebuilds the HTML from the markdown |
| `LICENSE.md` | terms, and the third-party notices you must ship with a game |
| `licenses/` | the Apache 2.0 and BSD texts those notices require |

## Install

Copy **all three** DLLs from `lib/` into your NVGT `lib/` folder:
`king_audio_engine.dll`, `fmod.dll`, `phonon.dll`. The plugin imports the other
two by name and will not load without them.

Then start every script with:

```angelscript
#pragma namespace sound upcoming
#pragma plugin king_audio_engine
```

Both lines are required. See section 1 of the guide for why, and for what to do
when you compile your game rather than interpret it.

## Read the guide

Open `king_audio_engine_EN.html` or `king_audio_engine_TR.html` in a browser.
Each has a contents list down the side that jumps to any section, and a filter
box for finding one by name. The two link to each other, so you can switch
language without going back to the folder.

Both are single files with nothing loaded from the network, so they work from
disk, offline, and from a USB stick.

After editing the markdown, rebuild them:

```
python tools/build_html.py
```

## Run the tests

```
cd tests
run_all.cmd                  or: run_all.cmd D:\path\to\nvgt
```

Every script prints a line per assertion and ends with a `RESULT` line. All of
them should read `0 failed`. Tests that need a microphone print `SKIP` and pass
when there is no input device.

The scripts double as worked examples: each one is a readable tour of the part
of the API it checks, and several are written to be **listened to** as well as
run.

## Play with it

```
cd demo
nvgt.exe playground.nvgt          walk around and listen
nvgt.exe playground.nvgt demo     a scripted tour that needs nobody at the keyboard
```

One looping source ten units north of you. Arrow keys move, shift with left or
right turns, and single keys toggle HRTF, drop a stone wall between you and the
source, cycle reverb presets and impulse responses, and step through the
near-field settings. Everything is announced with speech.

## License

Copyright (c) 2026 Zodiac Games (Eray Bolat). Use it to build your own projects;
do not redistribute or publish a modified version without written permission.

The plugin is built on FMOD, Steam Audio and Opus, and those carry obligations
of their own -- **FMOD in particular requires attribution and, for commercial
projects, registration with Firelight**. `LICENSE.md` lists exactly what you
have to do when you ship. Read it before you publish anything built on this.

## Where to start

* New to the engine: sections 1 to 5 of the guide, then run
  `tests/01_playback_unpacked.nvgt` and read it alongside.
* Shipping encrypted audio: section 11, then `tests/02` and `tests/03`.
* Building a 3D world: sections 9 and 14, then `demo/playground.nvgt`.
* Building voice chat: sections 12, 13 and 15, then `tests/15` and `tests/net/`.
