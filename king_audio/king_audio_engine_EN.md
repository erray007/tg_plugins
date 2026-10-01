# king_audio_engine

An audio engine plugin for NVGT, built on **FMOD Core** for mixing and effects,
**Steam Audio** for binaural 3D, and an **embedded Opus** codec for voice. It
replaces NVGT's built-in sound classes rather than sitting beside them.

Everything in this document was checked against the engine source and against
the test suite in `tests/`, which runs 398 assertions across sixteen scripts.
Where the engine does something surprising, this guide says so rather than
describing what it ought to do.

---

## 1. Installation

**Copy all three DLLs** from this pack's `lib/` folder into your NVGT `lib/`
folder:

| File | What it is |
|------|------------|
| `king_audio_engine.dll` | the plugin |
| `fmod.dll` | FMOD Core, the mixer the plugin drives |
| `phonon.dll` | Steam Audio. Large, because it carries the HRTF dataset. |

All three are required. The plugin imports the other two by name, and NVGT
simply fails to load it if either is missing.

**Put `sound_pool.nvgt`** somewhere your scripts can `#include` it.

**Start every script** that uses the engine with two lines:

```angelscript
#pragma namespace sound upcoming
#pragma plugin king_audio_engine
```

Both are required. Without the namespace pragma the plugin's `sound` and
`mixer` types collide with NVGT's built-in ones and compilation fails with
`asALREADY_REGISTERED`.

What the first line actually does is move NVGT's **own** sound API into a
namespace, freeing the plain names for the plugin. The name is yours to
choose: `upcoming` is only a convention, and `#pragma namespace sound legacy`
works identically. NVGT's built-in classes are then reachable as
`upcoming::sound`, should you ever want both.

A program that only moves audio bytes around -- a relay server, say -- should
not load the plugin at all. See `tests/net/voice_server.nvgt`.

### Shipping a compiled game

NVGT loads plugins from a `lib/` folder **next to the executable**, not from
your NVGT installation. Compile a script into a folder with no `lib/` beside it
and it will exit immediately with no message. Ship the three DLLs in a `lib/`
folder alongside your `.exe`.

---

## 2. Coordinates and rotation

| Axis | In your script |
|------|----------------|
| X | left and right; positive is right |
| Y | forward and back; positive is forward |
| Z | up and down; positive is up |

FMOD internally uses a different arrangement, and Steam Audio a third. The
engine converts. **Always pass your own world coordinates, never
pre-converted ones.**

Rotation is in **degrees**, not radians, and it describes where the listener is
facing: `0` is +Y (forward), `90` is +X (right), `180` is behind, `270` is left.

---

## 3. Hello world

```angelscript
#pragma namespace sound upcoming
#pragma plugin king_audio_engine

void main() {
	sound s;
	if (!s.load("footstep.ogg")) return;
	s.play_wait();
}
```

And the same sound placed in the world:

```angelscript
sound s;
s.load("footstep.ogg");
s.set_hrtf(true);
s.play();

// listener at the origin facing north, source four units to the right
s.set_position(0, 0, 0,   4, 0, 0,   0);

king_system_update();   // once per frame, at the end of your loop
```

---

## 4. Global functions and properties

| Symbol | Meaning |
|--------|---------|
| `bool SOUND_AVAILABLE` | the engine started successfully |
| `float sound_master_volume` | master output, `0` to `100` linear. Values above 100 are clamped. |
| `void set_listener(float x, float y, float z, float rotation_deg)` | set the global listener; call once per frame |
| `float listener_x`, `listener_y`, `listener_z`, `listener_rotation` | read it back |
| `void king_system_update()` | flush FMOD state; call once per frame |
| `bool king_global_hrtf` | every **newly created** sound starts with HRTF on. Default `false`. |
| `bool king_realistic_distance` | switch distance attenuation from linear to `1/r` |
| `float king_hrtf_blend_distance` | near-field HRTF ramp; see section 9 |
| `float king_hrtf_near_radius` | near-field direction pull; see section 9 |
| `void sound_master_eq(float low, float mid, float high)` | three-band master EQ in dB |
| `float sound_master_eq_low`, `_mid`, `_high` | read or write one band |
| `uint sound_output_device`, `uint sound_output_device_count`, `string[]@ sound_output_devices` | output device selection |
| `uint sound_input_device`, `uint sound_input_device_count`, `string[]@ sound_input_devices` | microphone selection |
| `void set_default_pack(king_pack@)` / `(king_virtual_pack@)` | unqualified loads look here |
| `bool king_encrypt_file(in, out, key)` / `king_decrypt_file(in, out, key)` | encrypt a loose file; see section 11 |
| `bool sound_capture_start(const string &in filename, float seconds = 60)` | record the engine's own output to a wav while it keeps playing |
| `bool sound_capture_stop()`, `bool sound_capture_recording()`, `float sound_capture_elapsed()` | control and inspect that capture |
| `bool sound_environment_*` | acoustic geometry; see section 10 |
| `int opus_*` | the voice codec; see section 13 |

`sound_capture_*` deserves a mention here rather than being buried: it taps the
master bus while everything plays normally, which is how you get an objective
recording of a fault that has to be heard to be provoked.

---

## 5. The `sound` class

### Loading

```angelscript
bool load(const string &in filename, king_pack@ pack = null);
bool load(const string &in filename, king_virtual_pack@ pack);
bool stream(const string &in filename, king_pack@ pack = null);
bool stream(const string &in filename, king_virtual_pack@ pack);
bool load_url(const string &in url);
bool load_samples(array<int16>@ samples, int sample_rate = 44100, int channels = 1);
bool load_pcm(const string &in data, int sample_rate = 44100, int channels = 1);
bool push_memory(const string &in data, bool end_stream = false, int pcm_rate = 0, int pcm_channels = 0);
bool close();
```

`load` decodes the whole file into memory; `stream` decodes on demand. Use
`stream` for music and long ambiences, `load` for anything short you will play
often.

`push_memory` is different in kind: it feeds a circular buffer the engine plays
from, so you never load a file at all. That is the voice-chat path, and it has
its own section (15).

`loaded_filename` reports what you asked for. A failed load leaves the sound
inactive and returns `false`.

### Playing

```angelscript
bool play(bool reset_loop_state = true);
bool play_looped();
bool play_wait();          // blocks until the sound finishes
bool pause();
bool stop();
bool seek(float position_ms);
void set_length(float length_ms = 0);   // schedule a stop
```

`stop()` keeps the sound loaded so you can play it again; `close()` releases it.

### State

```angelscript
bool active;         // loaded
bool playing;
bool paused;
float length;        // milliseconds
float position;      // milliseconds
```

### Volume, pitch and pan

| Property | Unit | Range | Notes |
|----------|------|-------|-------|
| `volume` | decibels | clamped to `-100` .. `0` | reads back exactly; `-100` is silence |
| `pitch` | percent | `1` upwards | **needs a channel**: writing it before `play()` does nothing and it reads back as `100` |
| `pan` | `-100` .. `100` | clamped | reads back, including a value set before `play()` |

`pitch_lower_limit` is `1`.

Panning is worth a note. FMOD Core has `setPan` but no `getPan` -- panning is a
mix matrix, not a readable scalar -- so the engine remembers the last value you
set. That is not merely a convenience: `slide_pan` starts from `get_pan()`, so
without the stored value every pan slide would begin at centre no matter where
the sound actually was.

### Sliding

```angelscript
bool slide_volume(float target_db, uint duration_ms);
bool slide_pitch(float target_percent, uint duration_ms);
bool slide_pan(float target, uint duration_ms);

bool sliding, volume_sliding, pitch_sliding, pan_sliding;   // read-only
```

A slide needs a channel: all three return `false` before `play()`. While one
runs, the matching property reports the **interpolated** value rather than the
end point. Writing the property directly cancels a running slide on that
parameter. A slide always starts from where the sound currently is, so
`slide_pan(100, 500)` on a hard-left sound sweeps the whole way across.

### 3D positioning

```angelscript
bool set_position(float lx, float ly, float lz,
                  float sx, float sy, float sz,
                  float rotation_deg = 0,
                  float pan_step = 1, float volume_step = 1);
void set_hrtf(bool enable = true);
```

The first three arguments are the listener, the next three the source.

`volume_step` sets how far a sound carries: with the default linear model it
reaches silence at `125 / volume_step` units, so `volume_step = 0.5` doubles the
audible range.

`pan_step` only affects the **non-HRTF** path. With HRTF on, direction comes
from geometry and the head-related transfer function and `pan_step` is not
consulted at all. Shape the near field with the two settings in section 9
instead.

### Routing and effects

```angelscript
bool set_mixer(mixer@ m = null);          // null routes back to the master
int  set_fx(const string &in fx, int index = -1);
```

`set_mixer` works on a sound that has not started yet: the routing is stored and
applied when the sound gets a channel. `mixer.add_sound` does not -- see
section 6.

---

## 6. The `mixer` class

A mixer is an FMOD channel group. Sounds routed into it share its volume,
pitch, pan, effects and reverb, and mixers nest, so you can build the usual bus
tree: music and sfx into master.

```angelscript
mixer bus, master;
sound s;
s.load("theme.ogg");
s.set_mixer(bus);          // works before play()
bus.set_mixer(master);     // nest one bus inside another
bus.volume = -6;           // decibels, like a sound
```

### Routing

```angelscript
bool set_mixer(mixer@ m = null);
bool add_mixer(mixer@ child);
bool remove_mixer(mixer@ child);
bool add_sound(sound@ s);
bool remove_sound(sound@ s);
```

`add_sound` and `remove_sound` move a **live channel** between groups, so the
sound has to be playing already; both return `false` otherwise. To route a
sound that has not started yet, use `sound.set_mixer`.

Volume, pitch, pan and the three slide calls behave exactly as they do on a
sound, in the same units.

### Reverb

```angelscript
bool set_reverb_preset(const string &in preset, float wet = 0, float dry = -80);
bool set_reverb(float decay_time_ms, float wet = 0, float dry = -80,
                float diffusion = 80, float density = 60,
                float early_delay = 5, float late_delay = 10,
                float hf_reference = 5000, float hf_decay_ratio = 50,
                float low_shelf_freq = 250, float low_shelf_gain = 0,
                float high_cut = 8000, float early_late_mix = 60);
void remove_reverb();
```

Presets: `room`, `hall`, `cave`, `bathroom`, `arena`, `hangar`, `forest`,
`tunnel`, `underwater`. An unknown name returns `false` and changes nothing.

`wet` and `dry` are in dB; `decay_time` is in milliseconds. Calling either
function again on a mixer that already has an algorithmic reverb updates the
existing DSP's parameters rather than rebuilding it, so it is safe to call every
tick while a player stands in a reverb region.

### Convolution reverb

```angelscript
bool set_convolution(const string &in wav_path, float wet = 0, float dry = 0, bool linked = false);
bool set_convolution(const string &in name, king_pack@ pack, float wet = 0, float dry = 0, bool linked = false);
```

Convolution puts the sound in the exact space an impulse response was recorded
in. It costs noticeably more CPU than the algorithmic reverb above. The IR must
be a PCM wav (16, 24 or 32 bit); a missing or unparsable file returns `false`.

---

## 7. Effects

```angelscript
int set_fx(const string &in fx, int index = -1);
```

The string is colon separated: `"name:param1:param2:..."`. Omitted parameters
keep FMOD's defaults. Every call appends another DSP and returns its index, so
effects stack in the order you add them.

### Naming an effect

Prefix the string with `$someid` to give the effect a name:

```angelscript
s.set_fx("$room:reverb:1200");   // create
s.set_fx("$room:reverb:3000");   // UPDATE the same DSP in place
s.set_fx("$room");               // remove it
s.set_fx("");                    // remove everything
s.set_fx("", 2);                 // remove the effect at index 2
```

Updating in place matters when a game re-applies an effect every frame while
the player stands somewhere. Rebuilding a reverb DSP fifty times a second edits
the live mixer graph fifty times a second, which crackles and kills the tail.

Reusing an id with a **different** effect type is refused and returns `-1`, as
is an unknown effect name.

### When an effect seems to do nothing

Every effect in the table above works. When one appears not to, it is nearly
always one of these three, and all three were measured rather than guessed.

**A wet/dry effect at 100% wet cancels itself.** `flange` and `chorus` work by
mixing a moving delayed copy back against the dry signal; the comb filtering you
hear *is* that interference. Set `mix` to 100 and there is no dry signal left to
interfere with, and a delayed copy of a steady sound is just that sound again.
Measured on a pure tone: at `mix = 100` a flanger produced 0.19 dB of amplitude
variation, indistinguishable from no effect; at `mix = 50` it produced 1.01 dB.
Leave the mix near its default of 50.

**A dynamics effect only acts on what crosses its threshold.** `limiter` does
nothing to a source already below its ceiling, and that is correct. FMOD clamps
the ceiling to -12 .. 0 dB, so a value like -40 is silently treated as -12.
Measured: a tone peaking at -6.06 dBFS through `limiter:10:-12:0` came out at
-11.83 dBFS; the same limiter on a quiet ambience changed nothing at all, to the
last decimal.

**A tail effect is invisible on a continuous source.** `reverb`, `freeverb`,
`echo`, `itecho` and `delay` change the envelope, not the spectrum. Feed them
unbroken noise and the output measures almost identical to the input, because
reverberated noise is still noise. Feed them a short blip and the difference is
total: measured on a 150 ms blip, the dry signal was silence 300 ms later while
every one of those five was still sounding between -24 and -33 dBFS.

The general rule: **judge an effect with a signal that can show it.** An
impulse for anything with a tail, a steady tone for anything that modulates, and
something loud for anything that responds to level.

### When an effect takes hold

Measured, not assumed. An effect set **before** `play()` is present from the
first sample: a 300 Hz lowpass measured -12.6 dB of high-band energy in the very
first 20 ms window of the recording. An effect added **while** a sound plays
lands within one 20 ms window of the call -- FMOD's next mix block, and as fast
as it can be.

Effects do not fade in. If a sound seems to start dry and acquire an effect a
moment later, the effect was applied after `play()`.

### Reference

Parameters are listed in the order they appear in the string.

| Effect | Parameters |
|--------|------------|
| `reverb` | decay_ms, early_delay, late_delay, hf_reference, hf_decay_ratio, diffusion, density, low_shelf_freq, low_shelf_gain, high_cut, early_late_mix, wet_db, dry_db |
| `freeverb` | dry (0-1), wet (0-1), roomsize (0-1), damp (0-1), width (0-1) -- a legacy-compatible mapping onto the reverb above |
| `echo` | delay_ms, feedback, dry_db, wet_db |
| `itecho` | wet_dry_mix, feedback, left_delay, right_delay, pan_delay |
| `delay` | ch0_ms, ch1_ms, max_delay_ms |
| `chorus` | mix, rate, depth |
| `flange` | mix, depth, rate |
| `tremolo` | frequency, depth, shape, skew, duty, square, phase, spread |
| `distortion` | level (0-1) |
| `lowpass` | cutoff_hz, resonance |
| `highpass` | cutoff_hz, resonance |
| `lowpass_simple` | cutoff_hz |
| `highpass_simple` | cutoff_hz |
| `itlowpass` | cutoff_hz, resonance |
| `bandpass` | frequency, q, gain |
| `parameq` | centre_hz, bandwidth, gain_db |
| `three_eq` | low_gain, mid_gain, high_gain, low_crossover, high_crossover, crossover_slope |
| `multiband_eq` | five bands of filter, frequency, q, gain (twenty values) |
| `compressor` | threshold_db, ratio, attack_ms, release_ms, makeup_db |
| `limiter` | release_ms, ceiling_db, maximizer_gain_db |
| `normalize` | fade_ms, threshold, max_amp |
| `pitchshift` | pitch (0.5-2), fft_size, overlap |
| `fader` | gain_db |
| `volume` | linear volume 0-1, converted to dB internally (legacy compatible) |
| `lvolume` | linear amplitude, converted to dB internally (legacy compatible) |
| `oscillator` | type, rate_hz |

Mixers take the same `set_fx` call, and the effect then applies to everything
routed into them.

---

## 8. Master EQ and master volume

```angelscript
sound_master_volume = 80;      // 0..100 linear
sound_master_eq(2, 0, -3);     // +2 dB lows, flat mids, -3 dB highs
sound_master_eq_mid = 1.5;     // or one band at a time
```

The master EQ runs after every mixer, so it is the last thing before the sound
card. For amplification above unity use a `fader` effect with a positive gain;
`sound_master_volume` clamps at 100.

---

## 9. HRTF and 3D

Two ways to switch it on:

```angelscript
king_global_hrtf = true;                  // every NEWLY created sound
sound s; s.load("x.ogg"); s.set_hrtf(true);   // or one sound at a time
```

`king_global_hrtf` applies at creation, so changing it does not retrofit sounds
that already exist. `set_hrtf` works at any time, including while playing.

HRTF needs a stereo output device. A stereo source is run through two binaural
effects with a small angular spread and summed, which keeps a stereo asset wide
instead of collapsing it to a point.

### Near-field tuning

Two global settings shape what happens as a source comes close. Both are in
world units, and `0` disables either one.

| Property | Default | Meaning |
|----------|---------|---------|
| `king_hrtf_blend_distance` | `3.0` | HRTF reaches full strength at this distance. Closer than that, the spatialised signal is mixed back towards the dry centre in proportion. |
| `king_hrtf_near_radius` | `1.5` | Inside this distance the direction is pulled towards the front, so a source passing through the listener glides from one side to the other instead of flipping. |

Why they exist is worth a paragraph, because the defaults were chosen by
measurement rather than taste.

Direction in a head-related transfer function is pure geometry, and geometry is
brutal at close range. A source one tile to your right is at 90 degrees; one
tile to your left is at 90 degrees the other way. If your game moves on whole
tiles, a character walking past you crosses that entire 180 degrees **in a
single frame**. Measured with a steady mono source and the ramp switched off,
the left/right level difference stayed flat at about 12 dB from four tiles all
the way in to half a tile, and then flipped 18.2 dB in one step. It does not
sound like someone walking past. It sounds like a wall in front of you with the
sound jumping around its edge.

`king_hrtf_blend_distance` softens the near field the way `legacy_sound` does,
by weakening the spatialisation itself as the source approaches. On its own it
takes that 18.2 dB step down to about 6.8 dB, but it also shifts the timbre on
the way in, because a fully dry signal is a different sound from a fully
spatialised one.

`king_hrtf_near_radius` fixes the same step without touching timbre: instead of
weakening the effect it bends the direction towards the front, so the crossing
becomes an arc through the front rather than a jump across the head. With both
at their defaults the crossing step measures 5.3 dB, and the far field is
completely unchanged -- still 12 dB at four tiles.

If a source in your game can never pass through the listener, you lose nothing
by setting both to `0`.

---

## 10. Sound environment

Register the solid geometry of your world and the engine muffles sounds that
have something between them and the listener.

Occlusion is a **filter, not a volume change**: an occluded sound keeps its
level and loses its high end, which is what a wall actually does to speech.

```angelscript
sound_environment_add_material("thick_stone", 0.05, 0.04, 0.03, 0.05, 0.02, 0.01, 0.01);
sound_environment_add_wall(-1, 1, -20, 20, -5, 5, "thick_stone", 1);
sound_environment_add_platform(-30, 30, -30, 30, -1, 0, "thick_stone", 3);
sound_environment_commit();
```

```angelscript
bool sound_environment_add_wall(float minx, float maxx, float miny, float maxy,
                                float minz, float maxz,
                                const string &in material = "generic", int id = -1);
bool sound_environment_add_platform(/* same arguments */);
bool sound_environment_remove_wall(int id);
bool sound_environment_add_material(const string &in name,
                                    float abs_low, float abs_mid, float abs_high,
                                    float scattering,
                                    float trans_low, float trans_mid, float trans_high);
void sound_environment_reset();
void sound_environment_commit();
bool sound_environment_active;
int  sound_environment_check_wall(float lx, float ly, float lz, float sx, float sy, float sz);
string sound_environment_debug();
```

A wall is an axis-aligned box. Absorption and transmission are per frequency
band, `0` to `1`; scattering is how diffuse the reflection is.

**The occlusion filter advances per `set_position` call, not over time.** Each
call moves the cutoff a quarter of the remaining distance towards its target, so
a game that positions its sounds every frame arrives in about twenty frames.
Position a sound once and wait and the cutoff only ever moves a quarter of the
way: measured on a wall that should take it to 491 Hz, a single call left it at
17967 Hz, which is not audible as occlusion at all. If your occlusion sounds
weak, count your `set_position` calls before you touch the materials.

For reference, the same source ten units away with and without a wall between,
driven properly: behind the wall the cutoff settles at 491 Hz and the high-to-low
band ratio is -20.1 dB; on the clear line the cutoff is 21999 Hz and the ratio is
+9.9 dB. Thirty decibels apart, and unmistakable.

Two more contracts that are easy to guess wrong:

* **`sound_environment_active` means the subsystem is running**, not that any
  geometry is loaded. It turns on with the first wall and stays on.
  `sound_environment_reset()` clears the walls but leaves it `true`.
* **`sound_environment_commit()` is currently a no-op.** Walls take effect as
  soon as they are added. Call it anyway after a batch of geometry changes, so
  your code keeps working if staging is ever reintroduced.

`sound_environment_check_wall` returns non-zero when something is between the
two points, which is useful for gameplay decisions as well as debugging.
`sound_environment_debug()` returns a one-line summary of wall count, listener
position and the current filter state.

---

## 11. Packs and encryption

There are two ways to ship encrypted audio, and they are not the same thing.

* **`king_pack`** is a single archive file. One `.dat` next to your executable
  holds every asset, each one encrypted.
* **`king_virtual_pack`** is a **directory** on disk whose files are each
  encrypted individually. Nothing is bundled; the folder still looks like a
  folder, but its contents are unreadable without the key. Use it when you want
  to patch single files, or during development when a bundle would be in the
  way.

Both expose the same reading API, so the rest of your code never has to know
which one it is talking to.

### Building an archive

`open()` comes first -- it creates the file if it is not there -- and
`add_file` takes the **source path on disk first, the name inside the pack
second**:

```angelscript
king_pack p;
p.open("game.dat", "your-key-here");                      // create or open
p.add_file("build/music/theme.ogg", "music/theme.ogg");   // disk path, then internal name
p.add_from_memory("answer=42", "config.txt");             // data, then internal name

set_default_pack(p);                 // optional: unqualified loads look here
sound s;
s.load("music/theme.ogg");           // found inside game.dat
s.load("music/theme.ogg", p);        // or name the pack explicitly
```

The same two calls build an encrypted directory instead:

```angelscript
king_virtual_pack vp;
vp.open("sounds", "your-key-here");            // creates the folder if needed
vp.add_file("build/step.ogg", "step.ogg");     // copied in and encrypted on the way
sound s;
s.load("step.ogg", vp);
```

### Reading

```angelscript
bool   open(const string &in path_or_directory, const string &in key);
void   close();
bool   add_file(const string &in disk_path, const string &in internal_name);
bool   add_from_memory(const string &in data, const string &in internal_name);
uint64 get_file_count();
string get_file_name_at(uint64 i);
string get_file_content(const string &in name);   // decrypted
bool   file_exists(const string &in name);
uint64 get_file_size(const string &in name);
bool   extract_file(const string &in name, const string &in out_path);
string[]@ get_file_list();
```

`king_pack` adds archive maintenance on top:

```angelscript
bool   remove_file(const string &in name);   // unlinks the entry; the bytes stay
uint64 get_wasted_bytes();                   // how much dead weight that has left
bool   compact();                            // rewrite the archive without it
void   begin_batch();                        // see below
bool   end_batch();
bool   is_batching();
```

### Batching

Every add or remove ends by writing the whole directory to the end of the
archive and abandoning the previous copy. On a pack of a few thousand files
that directory is well over a hundred kilobytes, so installing twenty sounds
one after another writes it twenty times and throws nineteen away -- and that,
not the audio, is where a pack's dead weight comes from.

```angelscript
p.begin_batch();
for (uint i = 0; i < files.length(); i++) p.add_file(files[i], names[i]);
p.end_batch();          // one directory write for the whole batch
if (p.get_wasted_bytes() > 20 * 1024 * 1024) p.compact();
```

### Loose files

`king_encrypt_file` and `king_decrypt_file` encrypt a single file on disk. They
are the same operation -- a keyed XOR stream -- so running either one twice with
the same key gives the original bytes back.

```angelscript
bool king_encrypt_file(const string &in src, const string &in dst, const string &in key);
bool king_decrypt_file(const string &in src, const string &in dst, const string &in key);
```

You do **not** need these to play encrypted audio: open the directory as a
`king_virtual_pack` and the engine decrypts as it reads. Reach for them when you
want a decrypted copy on disk for some other tool.

### What a wrong key does

Nothing dramatic, which is the part to plan for. `open()` still succeeds and the
file list still reads, because names are not encrypted -- only payloads are.
What comes back from `get_file_content()` is noise, and `sound.load()` then
fails because the noise is not a recognisable audio file. **Treat a successful
`open()` as "the file is there", never as "the key was right."**

---

## 12. `king_microphone`

```angelscript
king_microphone m;
m.sample_rate = 48000;    // set these BEFORE start()
m.channels = 1;
m.buffer_length = 2.0;    // seconds of capture buffer
m.gain = 1.0;             // linear multiplier applied to captured samples
m.device = -1;            // -1 means the system default

m.start();
string pcm = m.get_data();   // only what is new since the last call
m.save("take.wav");
m.stop();
```

| Member | Notes |
|--------|-------|
| `bool start()` / `bool stop()` | begin and end capture |
| `bool active` | recording |
| `bool is_recording()` | asks the device, not the flag |
| `string get_data()` | **incremental**: only PCM16 captured since the previous call |
| `bool save(const string &in path)` | write the capture buffer to a wav |
| `bool play_back()` / `bool play_back(mixer@)` | hear yourself; route through a mixer if you like |
| `void stop_playback()` | stop monitoring |
| `int sample_rate`, `int channels`, `float buffer_length`, `float gain`, `int device`, `float volume` | configuration |

`sample_rate`, `channels` and `buffer_length` size the capture buffer and are
read once, when recording begins. Changing them mid-recording does nothing:
stop, change, start.

`get_data()` returning only new bytes is what makes it usable as a voice
source -- you call it once a frame and hand the result to the encoder. If your
loop stalls long enough for the record cursor to lap the read cursor, the
backlog is dropped rather than handed to you spliced and out of order.

`play_back()` routes the microphone to the speakers. Wear headphones; on open
speakers it is a feedback loop. Monitoring is independent of `get_data()`, so a
voice chat can transmit and let the local player hear themselves at the same
time.

---

## 13. Opus

Opus is what makes voice chat affordable: 20 ms of 48 kHz mono PCM is 1920
bytes, and Opus turns it into roughly 60 at 24 kbit/s. Measured on a steady
tone, the whole round trip compresses 23 to 1.

```angelscript
int enc = opus_encoder_create(48000, 1, 24000, 20);   // rate, channels, bitrate, frame_ms
int dec = opus_decoder_create(48000, 1, 20);

string packets = opus_encode(enc, pcm);   // length-prefixed opus packets
string back    = opus_decode(dec, packets);

opus_encoder_destroy(enc);
opus_decoder_destroy(dec);
```

**Ids are positive. `0` means the call failed** -- there is no negative id.
Supported sample rates are Opus's own: 8000, 12000, 16000, 24000, 48000.
Anything else, or more than two channels, returns `0`.

`opus_encode` buffers whatever you give it and emits only **complete** frames,
so you can hand it the irregular chunks a microphone poll returns and still get
well-formed packets out. Half a frame produces nothing and is kept for next
time. That also means the decoded length is your input rounded down to a frame
boundary.

Encoder settings, all returning `false` for an unknown id:

```angelscript
bool opus_encoder_set_bitrate(int id, int bitrate);
bool opus_encoder_set_complexity(int id, int complexity);      // 0-10
bool opus_encoder_set_fec(int id, bool enable);                // forward error correction
bool opus_encoder_set_dtx(int id, bool enable);                // stop sending during silence
bool opus_encoder_set_packet_loss(int id, int percentage);
bool opus_encoder_set_signal(int id, int signal_type);         // 3001 voice, 3002 music
bool opus_encoder_reset(int id);
bool opus_decoder_reset(int id);
```

Defaults are tuned for voice: 24 kbit/s, VBR, complexity 6, FEC on, DTX on,
5% expected packet loss, voice signal type.

Garbage decodes to an empty string rather than crashing, which is exactly how
you should treat it -- see section 15.

---

## 14. `sound_pool.nvgt`

`sound_pool` is the slot manager most games talk to instead of the raw `sound`
class. It owns a fixed set of slots, keeps each sound's world position and
range box, and re-positions every slot when you move the listener.

```angelscript
#include "sound_pool.nvgt"
sound_pool pool;

int slot = pool.play_3d("wind.ogg", listener_x, listener_y, listener_z,
                        source_x, source_y, source_z, facing, true);

// once per frame
pool.update_listener_3d(me_x, me_y, me_z, facing);
```

### Playing

```angelscript
int play_stationary(string filename, bool looping, bool persistent = false);
int play_1d(string filename, float listener_x, float sound_x, bool looping, ...);
int play_2d(string filename, float lx, float ly, float sx, float sy, bool looping, ...);
int play_3d(string filename, float lx, float ly, float lz,
            float sx, float sy, float sz, double rotation, bool looping, ...);
int play_extended_3d(/* the above plus ranges, offset, pan, volume, pitch, mixer, fx */);
```

Each returns a slot index, or `-1` if none was free. A *stationary* sound has
no position at all: use it for interface sounds.

The `_extended_` variants add a **range box** -- `left, right, backward,
forward, lower, upper` -- around the source. Inside the box on a given axis the
sound follows the listener on that axis, which is how you make a river or a wall
of machinery sound like a line rather than a point.

### Slot lifecycle

```angelscript
bool sound_is_active(int slot);
bool sound_is_playing(int slot);
bool pause_sound(int slot);       bool resume_sound(int slot);
void pause_all();                 void resume_all();
bool destroy_sound(int slot);     void destroy_all();
bool update_sound_position(int slot, int x, int y, int z);
bool update_sound_start_values(int slot, float pan, float volume, float pitch);
bool update_sound_range_3d(int slot, int left, int right, int back, int forward, int lower, int upper);
```

### Owners

Tag slots with a name so you can operate on a group:

```angelscript
pool.set_sound_owner(slot, "ambience", 1);
int s = pool.get_sound_by_owner("ambience", 1);
pool.destroy_sounds("ambience");
```

### Distance gating

```angelscript
pool.max_distance = 220;   // 0 disables gating
```

A slot outside the gate releases its audio handle and gets it back when you
come near again, so a map with hundreds of ambiences only costs channels for
the ones you can hear.

**The gate is Manhattan distance; the engine's attenuation is Euclidean.** On a
3D diagonal the two differ by up to a factor of 1.73, so a gate set exactly at
the audible range will cut off sounds that should still be heard. Set it
generously: with the default `volume_step` the engine reaches silence at 125
units, so a gate of about 220 guarantees the gate never silences anything
audible and does only the job it is meant to do -- freeing channels for things
that are genuinely far away.

### Configuration

```angelscript
pool.max_distance;              // gate, in units
pool.volume_step;               // audible range = 125 / volume_step
pool.pan_step;                  // non-HRTF path only
pool.behind_pitch_decrease;     // pitch drop for sources behind the listener
@pool.mixer = @some_mixer;      // route the whole pool
```

`behind_pitch_decrease` gives a front/back cue by dropping the pitch slightly
behind the listener. It is a real cue and it has a real cost: the pitch changes
in a step at the boundary, and that step is measurable in the waveform. Set it
to `0` if you would rather have silence at the boundary than a front/back hint.

---

## 15. Building Voice Chat

There is no drop-in voice class in this pack, on purpose: every game already
knows where its players are and how they are grouped, and a helper that
guesses at that gets in the way. What the engine gives you is the four pieces,
and they fit together in about fifty lines.

```
microphone -> opus_encode -> your network -> opus_decode -> push_memory -> a positioned sound
```

A complete, runnable server and client live in `tests/net/`. Read those rather
than a snippet here; what follows is the handful of decisions that separate a
voice channel that works from one that crackles.

**One decoder per talker.** An Opus decoder carries state between packets.
Feeding two people's audio through one decoder produces garbled output for
both, and the damage persists until the decoder reconverges.

**Never skip decoding a muted player.** Skipping packets desynchronises that
decoder, so unmuting produces noise until it recovers. Decode, then throw the
PCM away.

**A packet that will not decode is dropped, not escalated.** It is tempting to
treat a decode failure as "this stream is broken, tear it down". It is not: a
single reordered or corrupt datagram is normal on an unreliable channel.
Rebuilding the stream costs a refill of the jitter buffer, and that gap is
exactly what a listener calls a dropout. Ignore the packet and carry on.

**Feed at real time, or slightly ahead of it.** The receiver plays at exactly
the sample rate whatever the sender does, so a sender that averages 45 frames a
second instead of 50 drains the buffer on a schedule, and every refill is an
audible click. A microphone is its own clock and cannot get this wrong; a
synthetic source can, and will, if you pace it by restarting a timer after each
frame instead of counting frames due since the start.

**Filter on the server, not the client.** Relay a talker only to the listeners
close enough to hear them. A relay that forwards every packet to every player
works fine with three people in a room; with thirty it multiplies its own
upstream by thirty, the clients discard almost all of it, and the loss that
follows is heard as voice breaking up. The relay in `tests/net/` shows the
filter and lets you watch a client fall silent when it moves out of range.

**Stopping a talker.** When someone stops speaking, stop or close their sound
rather than leaving a starving stream running. `close()` releases the ring
buffer and every DSP attached to it, so anything you applied -- effects,
routing -- has to be applied again on the next burst. `stop()` keeps them and
lets the engine reattach them when a new channel appears, but the ring buffer
still holds the tail of the last burst, which can be heard again if the reader
wraps around before the next packet arrives. Pick deliberately.

---

## 16. Volume & Distance Reference

- **Sound volume:** -100 dB (silent) to 0 dB (full). Same scale as legacy NVGT/BGT, and it reads back.
- **Mixer volume:** -100 to 0 dB.
- **Master volume:** 0 (silent) to 100 (full), linear percentage. Values above 100 are clamped; for real amplification use a `fader` fx with a positive dB.
- **Distance:** with the default linear model a sound reaches silence at `125 / volume_step` units, so `volume_step = 0.5` doubles the audible range. `king_realistic_distance = true` switches to a `1/r` curve instead.
- **HRTF path:** direction comes from geometry and the HRTF; `pan_step` is not consulted at all. Shape the near field with `king_hrtf_blend_distance` and `king_hrtf_near_radius`.
- **Non-HRTF 3D path:** activates only once `set_position()` has been called at least once. It uses a flat FMOD rolloff, so distance attenuation is entirely the engine's own calculation.
- **2D / UI sounds:** never call `set_position()` and they stay perfectly centred.

---

## 17. Common Pitfalls

Every item here is something the test suite in `tests/` actually exercises.

1. **Missing the namespace pragma.** Without `#pragma namespace sound <name>` the plugin's `sound` and `mixer` collide with NVGT's built-ins and compilation fails with `asALREADY_REGISTERED`. The name itself is arbitrary.
2. **A compiled script cannot find the plugin.** NVGT loads plugins from a `lib/` folder **next to the executable**, not from your NVGT installation. Compile a script into a folder with no `lib/` beside it and it exits immediately.
3. **`ARGS[0]` is not your first argument.** It is the program slot: the script name when interpreted, an empty string once compiled. Real arguments start at `ARGS[1]`.
4. **Writing `pitch` before `play()` does nothing.** Pitch is a channel property and there is no channel until the sound plays; it reads back as `100` until then. The same is true of `slide_pitch`, `slide_pan` and `slide_volume`, which all return `false`.
5. **`add_sound` / `remove_sound` need a playing sound.** They move a live channel between groups. To route a sound that has not started yet, use `sound.set_mixer(mixer)`, which stores the routing and applies it when the channel appears.
6. **`set_fx` after `play`** is fine on an already-playing sound, but effects are attached to the channel: `close()` destroys them, and anything you cached about "which effects are applied" is stale the moment you close.
7. **Forgetting `king_system_update()`** makes 3D updates look sluggish or frozen. Call it once per frame.
8. **Calling `set_listener` per sound.** The last call wins. Use it once per frame from your main loop.
9. **Wrapping rotation in a radian conversion.** Rotation is already in degrees.
10. **3D positioning a stereo file without HRTF.** FMOD's classic 3D collapses stereo to mono. Either use HRTF or accept mono.
11. **Recreating an Opus encoder per packet.** Create once, reuse; and remember that an id of `0` means the call failed -- ids are always positive.
12. **Changing `mic.sample_rate` while recording.** It is read when recording starts. Stop, change, start.

---

## 18. The Test Suite

`tests/` holds sixteen standalone scripts, one per area of the engine. Each
prints a line per assertion and a summary, so a regression is visible without
reading any of them:

```
nvgt.exe tests\01_playback_unpacked.nvgt      run one
tests\run_all.cmd                             run them all
```

| Script | Covers |
|--------|--------|
| `01_playback_unpacked` | load, play, pause, seek, length, position, close |
| `02_encryption_unpacked` | `king_encrypt_file`, and playing encrypted loose files through a virtual pack |
| `03_pack_file` | building a `.dat`, listing, extraction, removal, wasted space, compaction, batching |
| `04_pack_playback` | loading and streaming straight out of an encrypted archive |
| `05_volume_pan_pitch` | units, ranges, clamping, what reads back |
| `06_sliding` | volume, pan and pitch slides and their flags |
| `07_hrtf_3d` | the listener, HRTF switches, near-field tuning, positioning |
| `08test_sound_pool` | slots, distance gating, owners, pause/resume/destroy |
| `09_microphone_record` | configuration, incremental capture, saving a wav |
| `10_microphone_monitor` | hearing yourself, gain, monitoring through a mixer |
| `11_mixer_reverb` | routing, nesting, reverb presets, convolution from an IR |
| `12_fx_chain` | all twenty-six effects, stacking, `$id` update-in-place, removal |
| `13_system_eq_capture` | devices, master volume, master EQ, capturing the engine output |
| `14_opus_codec` | encoder and decoder settings, framing, round trips |
| `15_push_stream_voice` | `push_memory`, and a local microphone-to-speaker voice loop |
| `16_environment` | walls, materials, occlusion checks, reset |

`tests/net/` adds a small voice relay server and client that carry the whole
pipeline over a real network connection. See its own README.

Tests that need a microphone print `SKIP` and pass when there is no input
device, so the suite is still meaningful on a machine without one.

---

## 19. What Is In This Pack

```
lib/king_audio_engine.dll     the plugin
lib/fmod.dll                  FMOD Core
lib/phonon.dll                Steam Audio (carries the HRTF dataset; it is large)
sound_pool.nvgt               the high-level slot manager
king_audio_engine_EN.html     this document, browsable, with a contents list
king_audio_engine_TR.html     the Turkish version, likewise
king_audio_engine_EN.md       the markdown these are built from -- edit this one
king_audio_engine_TR.md       and this one
tools/build_html.py           rebuilds the HTML after you edit the markdown
tests/                        the test suite, and tests/net/ for networked voice
demo/playground.nvgt          an interactive playground: walk around and
                              hear every setting, or run it with "demo" for a
                              scripted tour that needs nobody at the keyboard
```

All three DLLs are required. The plugin imports the other two by name and NVGT
will not load it if either is missing.

---

## 20. Status

| Feature | State |
|---------|-------|
| WAV / OGG / MP3 / FLAC playback | yes |
| Streaming and `push_memory` PCM | yes |
| 3D positioning, HRTF and non-HRTF | yes |
| Near-field direction tuning | yes |
| Mixer hierarchy and routing | yes |
| Algorithmic reverb and convolution from an impulse response | yes |
| Twenty-six DSP effects with update-in-place by id | yes |
| Master EQ and master volume | yes |
| Encrypted archives and encrypted directories | yes |
| Microphone capture and live monitoring | yes |
| Embedded Opus encoder and decoder | yes |
| Occlusion from registered geometry | yes |
| Recording the engine's own output to a wav | yes |
