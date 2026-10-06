/* The script-facing sound type.
 *
 * Volume is in dB with 0 meaning full scale, because that is what the game's
 * scripts already pass. Playback uses FMOD's own volume ramping on start and
 * stop: a channel that begins or ends at full amplitude produces a step, and
 * a step is a click.
 *
 * NOTE for scripts: NVGT has a built-in sound type of its own. A script that
 * wants THIS one must open with `#pragma namespace sound upcoming`, which
 * moves the built-in type out of the global namespace. Without that line a
 * script silently gets NVGT's sound and never touches this engine at all.
 */

#pragma once
#include <string>
#include <cmath>
#include "tga_engine.h"
#include "tga_space.h"
#include "tga_dsp.h"

static float tga_db_to_linear(double db) {
	if (db <= -100.0) return 0.0f;
	return (float)pow(10.0, db / 20.0);
}

struct tga_sound {
	int refcount;
	FMOD_SOUND* snd;
	FMOD_CHANNEL* channel;
	std::string path;
	double volume_db;
	/* Shared with the DSP, which outlives this object when a channel is still
	fading. Allocated once per sound and never replaced, so the DSP can hold
	a copy for as long as it needs. */
	std::shared_ptr<tga_space_snapshot> space;
	FMOD_DSP* dsp;
	/* The engine generation these handles belong to; see g_tga_generation. */
	unsigned int nesil;

	tga_sound() : refcount(1), snd(nullptr), channel(nullptr), volume_db(0.0), dsp(nullptr), nesil(0), space(std::make_shared<tga_space_snapshot>()) {}

	void add_ref() { refcount++; }
	void release() { if (--refcount < 1) { close(); delete this; } }

	/* True when these handles belong to a destroyed engine - either because
	the system is gone, or because it was torn down and re-created since this
	sound was loaded. Checking only for a null system missed the second case
	and released handles from the previous system. */
	bool olu() const { return !g_tga_system || nesil != g_tga_generation; }

	bool load(const std::string& p) {
		if (!g_tga_system) return false;
		close();
		tga_drain_pending(false);
		if (FMOD_System_CreateSound(g_tga_system, p.c_str(),
			FMOD_LOOP_OFF | FMOD_2D, nullptr, &snd) != FMOD_OK) {
			snd = nullptr;
			return false;
		}
		path = p;
		nesil = g_tga_generation;
		return true;
	}

	bool close() {
		/* FMOD_System_Close invalidates every sound and channel the system
		owns, so once the engine is gone these handles dangle and must be
		dropped WITHOUT calling FMOD. Measured: a sound still loaded at
		shutdown threw a system exception here when the script released its
		handle at teardown. Every accessor carries this guard through olu(),
		including active() - which did not, so a sound reported itself active
		with a dangling handle after a shutdown. */
		if (olu()) { channel = nullptr; snd = nullptr; dsp = nullptr; path.clear(); return true; }
		tga_drain_pending(false);
		if (channel) {
			/* Fade the channel exactly as stop() does, then hand the sound to
			the pending list so the fade is not cut off by its release. */
			FMOD_CHANNEL* ch = channel;
			stop();
			if (snd) { g_tga_pending.push_back(tga_pending_release{ snd, nullptr, ch, 0 }); snd = nullptr; }
		}
		if (snd) { FMOD_Sound_Release(snd); snd = nullptr; }
		if (dsp) { tga_live_dsp_remove(dsp); FMOD_DSP_Release(dsp); dsp = nullptr; }
		path.clear();
		return true;
	}

	bool play() {
		if (olu() || !snd) return false;
		tga_drain_pending(false);
		/* THE DSP'S LIFETIME BELONGS TO ITS CHANNEL, NOT TO stop().
		
		A new channel is about to replace whatever the channel field holds, and the
		DSP currently attached belongs to the old one. Retiring it here - via
		stop(), which fades the old channel and parks the DSP for release -
		is what makes attach_dsp() below create a fresh one.
		
		MEASURED, three routes to a new channel and only one was covered:
		  stop() then play()  worked
		  the file ENDS, then play()        full scale, L == R, no HRTF
		  play() while already playing      same, plus the first voice
		                                    kept playing, orphaned
		Both broken routes left the dsp field non-null while the channel was dead or
		replaced, and attach_dsp returned early on it. In the game that is
		every repeated sound - footsteps, shots, animal voices - playing at
		full level, dead centre, with no distance, from the second play
		onward. tga_passthrough_count cannot see it: no DSP means no
		callback means no count.
		
		This also gives play() restart semantics, which is what NVGT's own
		sound::play() does, so a script retriggering a sound gets one voice
		rather than a layered second one. */
		if (channel) stop();
		if (FMOD_System_PlaySound(g_tga_system, snd, nullptr, true, &channel) != FMOD_OK) {
			channel = nullptr;
			return false;
		}
		FMOD_Channel_SetVolume(channel, tga_db_to_linear(volume_db));
		/* Ramp enabled: FMOD interpolates the gain over the first block rather
		than applying it as a step. */
		FMOD_Channel_SetVolumeRamp(channel, 1);
		/* THE SPATIALISER IS ATTACHED WHILE THE CHANNEL IS STILL PAUSED.
		
		Attaching it after unpausing lets the mixer run one or more blocks
		before the DSP exists, so the sound starts unspatialised and then
		switches to HRTF output - a jump in both amplitude and delay, heard as
		a pop at the start of every sound. The user heard it; the offline tests
		CANNOT see it, because in NRT mode nothing is mixed until update() is
		called, so the attach always lands before the first block there. On a
		real device the mixer never stops. This is the same blind spot as a
		thread-timing bug: an offline render has no second thread to race.
		
		Attaching while paused makes the race impossible by construction
		rather than unlikely. */
		attach_dsp();
		return FMOD_Channel_SetPaused(channel, false) == FMOD_OK;
	}

	/* Fade length for a click-free stop.
	
	MEASURED: without it, stopping mid-waveform produced a step of 0.4754 to
	zero, where the signal's own largest legitimate per-sample change was
	0.0484 - ten times the legitimate maximum, and the user heard it as a pop
	on every stop. FMOD_Channel_Stop ends the channel on a block boundary
	wherever the waveform happens to be; nothing about SetVolumeRamp helps,
	because the volume never changed - the signal simply ceased.
	
	10 ms spans several cycles of even a low tone, so the amplitude reaches
	zero gradually, and it is far too short to be felt as latency. */
	static const int STOP_FADE_MS = 10;

	/* Diagnostic: which parts of the stop actually run.

	Stopping one source - even one out of range and already silent - disturbs a
	SURVIVING source for about 390 samples and leaves its stream permanently 32
	samples late, bit-identical at that lag. Eliminated so far: the deferred
	release (the shift persists with the drain switched off entirely), channel
	virtualisation (it persists at SANAL 0), the pass-through fallback (all six
	legs zero), and split blocks (the DSP is always handed exactly 512). The
	user also confirmed by ear that the pop is there on a tone and absent on
	broadband noise, which matches the measurement: 6.05x the shape ratio on a
	tone, invisible against noise.

	That leaves the three FMOD calls below, so each is made separately
	switchable. Modes 1 and 2 are DIAGNOSTIC ONLY and leak channels on purpose
	- 1 never stops the channel and 2 never fades it - so nothing but a probe
	may select them. */
	static const int STOP_TAM = 0;        /* fade points + delay (normal) */
	static const int STOP_SADECE_FADE = 1;
	static const int STOP_SADECE_DELAY = 2;
	static const int STOP_DUZ = 3;        /* plain FMOD_Channel_Stop */
	/* The ORIGINAL behaviour, fade points plus SetDelay, kept selectable so the
	defect can be demonstrated side by side with the fix - by ear as well as by
	measurement. Nothing but a probe may select it. */
	static const int STOP_ESKI = 4;

	bool stop() {
		if (olu()) { channel = nullptr; dsp = nullptr; return false; }
		if (!channel) return false;
		unsigned long long parentclock = 0;
		/* Non-zero once a fade is pending, so the drain knows to stop the
		channel rather than release it while it is still sounding. */
		unsigned long long dur_saati = 0;
		if (g_tga_stop_mod == STOP_DUZ) {
			FMOD_Channel_Stop(channel);
		} else if (g_tga_rate > 0 &&
			FMOD_Channel_GetDSPClock(channel, nullptr, &parentclock) == FMOD_OK) {
			const unsigned long long n =
				(unsigned long long)g_tga_rate * (unsigned long long)STOP_FADE_MS / 1000ULL;
			/* Fade points and the delay both run on the PARENT clock. */
			if (g_tga_stop_mod != STOP_SADECE_DELAY) {
				FMOD_Channel_AddFadePoint(channel, parentclock, 1.0f);
				FMOD_Channel_AddFadePoint(channel, parentclock + n, 0.0f);
			}
			/* The stop is NOT scheduled with FMOD_Channel_SetDelay. Doing
			that shifted the output of every other channel by 32 samples -
			see the note on tga_pending_release::dur_saati for the
			measurement that isolated it. The drain stops this channel once
			the parent clock passes the fade's end instead, which keeps the
			fade intact and leaves other channels untouched.

			Mode 2 keeps the old call so the defect stays reproducible. */
			if (g_tga_stop_mod == STOP_SADECE_DELAY || g_tga_stop_mod == STOP_ESKI) {
				FMOD_Channel_SetDelay(channel, 0, parentclock + n, true);
			} else {
				dur_saati = parentclock + n;
			}
		} else {
			FMOD_Channel_Stop(channel);
		}
		/* The handle is dropped now even though the channel finishes its fade:
		FMOD owns the rest. playing therefore reports false immediately, which
		is what a caller asking for a stop means.
		
		The DSP goes with the channel it was attached to. Keeping it would make
		the next play() silently run without a spatialiser, because attach_dsp
		returns early when dsp is already set - measured as full-scale output
		from sources that should have been inaudible. It cannot be released
		here either, since the channel is still fading, so it waits in the
		pending list. */
		if (dsp) {
			/* Leaves the live list and joins the pending one: ownership moves,
			it is never in both. */
			tga_live_dsp_remove(dsp);
			g_tga_pending.push_back(tga_pending_release{ nullptr, dsp, channel, dur_saati });
			dsp = nullptr;
		} else if (dur_saati) {
			/* No DSP to hand over, but the channel still owes a fade: it has
			to reach the drain or it would play its fade tail forever. */
			g_tga_pending.push_back(tga_pending_release{ nullptr, nullptr, channel, dur_saati });
		}
		channel = nullptr;
		return true;
	}

	/* Guarded like every other accessor: after a shutdown a sound must not
	report itself active while holding a dangling handle. */
	bool active() const { return !olu() && snd != nullptr; }

	bool playing() const {
		if (olu() || !channel) return false;
		FMOD_BOOL p = 0;
		if (FMOD_Channel_IsPlaying(channel, &p) != FMOD_OK) return false;
		return p != 0;
	}

	double length() const {
		if (olu() || !snd) return 0.0;
		unsigned int ms = 0;
		if (FMOD_Sound_GetLength(snd, &ms, FMOD_TIMEUNIT_MS) != FMOD_OK) return 0.0;
		return (double)ms;
	}

	double position() const {
		if (olu() || !channel) return 0.0;
		unsigned int ms = 0;
		if (FMOD_Channel_GetPosition(channel, &ms, FMOD_TIMEUNIT_MS) != FMOD_OK) return 0.0;
		return (double)ms;
	}

	void set_volume(double db) {
		volume_db = db;
		if (!olu() && channel) FMOD_Channel_SetVolume(channel, tga_db_to_linear(db));
	}
	/* The game writes a position; nothing here smooths or filters it. The
	DSP reads the snapshot every mixer block, which is where interpolation
	belongs - the game only calls in when something changed (measured in this
	game: a walk past a source ticked the sound pool 636 times and reached
	the engine 19 times, once per footstep). */
	void set_position(double x, double y, double z) {
		space->x.store((float)x, std::memory_order_relaxed);
		space->y.store((float)y, std::memory_order_relaxed);
		space->z.store((float)z, std::memory_order_relaxed);
		space->positioned.store(true, std::memory_order_relaxed);
		attach_dsp();
	}

	/* The spatialiser is attached the first time the sound is both positioned
	and playing, whichever happens last - the game may position before play or
	after it. Index 0 is the head of the channel's chain, so the spatialiser
	runs after the channel's own fader. */
	void attach_dsp() {
		if (dsp || !channel) return;
		if (!space->positioned.load(std::memory_order_relaxed)) return;
		/* Reached either from play() while still paused - the normal path - or
		from set_position on a sound that is already playing. The second path
		does change the signal mid-stream; that is the game positioning a
		sound it had already started, and the alternative would be to give
		every sound an HRTF it may not want. */
		if (!tga_dsp_create(&dsp, space)) { dsp = nullptr; return; }
		if (FMOD_Channel_AddDSP(channel, 0, dsp) != FMOD_OK) {
			FMOD_DSP_Release(dsp);
			dsp = nullptr;
			return;
		}
		tga_live_dsp_add(dsp, channel);
	}

	double get_volume() const { return volume_db; }
};

static tga_sound* tga_sound_factory() { return new tga_sound(); }
