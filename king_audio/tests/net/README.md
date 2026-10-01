# Networked voice chat demo

A voice relay server and a client, small enough to read in one sitting, that
carry the whole path: **microphone -> Opus -> ENet -> Opus -> a positioned
sound**. Together they are about 250 lines.

## Running it

Open three terminals in this folder.

```
nvgt.exe voice_server.nvgt echo
nvgt.exe voice_client.nvgt alice 0 0 0 30
nvgt.exe voice_client.nvgt bob   2 0 0 30
```

Arguments are `<name> <x> <y> <z> <seconds> [tone]`. Wear headphones: `echo`
makes the server send a talker's own voice back so a single machine is enough
to hear the loop.

Add `tone` to transmit `../audio/tone440.wav` instead of the microphone. That
makes the pair run with no microphone, no speakers and a deterministic result,
which is how it is used as a test:

```
nvgt.exe voice_server.nvgt echo
nvgt.exe voice_client.nvgt alice 0 0 0 6 tone
nvgt.exe voice_client.nvgt bob   2 0 0 5 tone
```

Each client ends with a line like

```
  sent 270 packets, received 488 from 2 talker(s)
RESULT alice: transmitted, heard others
```

Two talkers here means the other client plus your own echo.

## What it demonstrates

**The server filters by distance.** `relay_voice()` sends a packet only to
peers within `AUDIBLE_RANGE`. Move one client out of range and watch the count
drop to its own echo alone:

```
nvgt.exe voice_client.nvgt bob 100 0 0 5 tone
    -> received 225 from 1 talker(s)
```

This is the part that is easy to leave out and expensive to leave out. A relay
that forwards every packet to every player still works with three people in a
room; with thirty it multiplies its own upstream by thirty, the clients discard
almost all of it, and the loss that follows is heard as voice breaking up.

**A bad packet is dropped, not escalated.** `speaker::feed()` ignores a packet
that will not decode. Tearing the stream down instead costs a refill, and that
gap is exactly what a listener calls a dropout.

**One decoder per talker.** Opus decoders carry state between packets; feeding
two people's audio through one decoder produces garbled output.

**The sender must feed at real time, or slightly ahead of it.** The receiver
plays at exactly 48 kHz whatever the sender does, so a sender that averages 45
frames a second instead of 50 drains the jitter buffer on a schedule, and every
refill is an audible click. The first version of this client paced the tone by
restarting a timer after each frame, which makes every interval
`max(20 ms, however long the loop took)` -- it measured 45 packets a second and
ticked about once a second. Counting frames due since the start instead
measures 49.8 and is silent. A microphone does not have this problem: it is its
own clock and produces exactly real time.

The same arithmetic decides your test tone. `audio/loop440.wav` is one second of
440 Hz with no fades, so it holds exactly 440 whole cycles and wrapping to the
start is phase-continuous. A file with fade-in and fade-out ticks once per loop
instead, and you will spend a while blaming the network for it.

**The relay needs no audio plugin.** `voice_server.nvgt` moves bytes and never
decodes them, so it does not load king_audio_engine at all.

## Two things that will trip you up

* `ARGS[0]` is the program slot, not your first argument: it holds the script
  name when the file is interpreted and an empty string once it is compiled.
  Real arguments start at `ARGS[1]`.
* A **compiled** script looks for plugins in a `lib/` folder next to the
  executable, not in your NVGT installation. Compile these two and run them
  from this folder and the client exits immediately, because there is no
  `lib/king_audio_engine.dll` beside it. Either run them through `nvgt.exe` as
  above, or copy the pack's `lib/` folder next to the executables.
