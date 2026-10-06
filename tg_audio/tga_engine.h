/* FMOD system ownership.
 *
 * The master channel group is left EMPTY on purpose: no EQ, no limiter, no
 * sanitizer. The previous engine put a three-band EQ and a one-second-release
 * limiter here, and a single peak reaching the limiter ducked the entire mix
 * for a second. legacy_sound, which sounded clean in this game, has nothing
 * on its master either. Nothing in this file attaches a DSP to the master,
 * and nothing later should.
 */

#pragma once
#include <fmod.h>
#include <fmod_errors.h>
#include <vector>
#include <thread>
#include <chrono>
#include "tga_phonon.h"

FMOD_SYSTEM* g_tga_system = nullptr;
static int g_tga_rate = 0;
static int g_tga_block = 0;
/* Whether the output is the offline renderer. The shutdown fade needs
different stopping conditions in the two modes and cannot guess. */
static bool g_tga_nrt = false;
/* Bumped on every init.
 *
 * A sound that outlived an init -> shutdown -> init cycle passed the
 * "is the system null" guard, because after the second init the pointer is
 * non-null again - and then called FMOD_Sound_Release on a handle belonging
 * to the destroyed system. Comparing generations instead of null-checking
 * catches that: handles from an earlier generation are dead whatever the
 * current pointer says. */
static unsigned int g_tga_generation = 0;

/* Channel limits, settable before init.
 *
 * maxchannels is FMOD's VIRTUAL voice count - how many Channel objects can
 * exist. The number actually mixed is the SOFTWARE channel count, which
 * defaults to 64, and the difference is what FMOD virtualises. The 1500
 * channel stress test measured "total 512, real 64, virtual 448": every
 * play() succeeded and only 64 sources were audible.
 *
 * That matters twice over. For the game, a source that gets virtualised goes
 * silent without an error, which is about the hardest symptom to attribute.
 * And for measuring the cost of creating a spatialiser: with 64 real
 * channels, 1436 of those 1500 effects were never processing, so a test that
 * only varies the number CREATED says nothing about contention between
 * effects that are actually running. */
static int g_tga_max_channels = 512;
static int g_tga_software_channels = 0;   /* 0 = FMOD default */

static void tga_set_max_channels(int n) { if (n > 0) g_tga_max_channels = n; }
static int tga_get_max_channels() { return g_tga_max_channels; }
static void tga_set_software_channels(int n) { if (n >= 0) g_tga_software_channels = n; }
static int tga_get_software_channels() {
	if (!g_tga_system) return g_tga_software_channels;
	int n = 0;
	FMOD_System_GetSoftwareChannels(g_tga_system, &n);
	return n;
}

/* DEFERRED SOUND RELEASE.
 *
 * close() has to fade the channel for the same reason stop() does (measured:
 * a close while playing left a 0.4754 step where the legitimate maximum was
 * 0.0484), but releasing the FMOD_SOUND cuts the fading channel off and the
 * step comes straight back. So the sound is parked here with the channel that
 * is still fading on it, and released once that channel reports it has
 * stopped.
 *
 * The DSP is parked here too, and for a sharper reason. A DSP belongs to the
 * channel it was added to, so when stop() ends a channel the spatialiser has
 * to go with it. It cannot be released immediately - the channel is still
 * fading and would lose its spatialiser mid-fade - so it waits here with the
 * sound.
 *
 * MEASURED, and this is why it matters: keeping the DSP across a stop meant
 * that play() created a fresh channel while attach_dsp() saw a non-null dsp
 * and returned early, so the second and every later playback of a sound ran
 * with NO spatialiser at all - full level, no direction, no distance. Twenty
 * out-of-range sources churned through stop/play peaked at FULL SCALE where
 * they should have been silent. In a game that is every footstep, every shot
 * and every animal voice after its first play.
 *
 * Drained from load, play, close and tga_render. A game loop that only plays
 * and never loads would hold a few sounds longer than necessary; that is a
 * bounded delay, not a leak, and Phase 3 gives the game a per-frame call that
 * drains it.
 */
struct tga_pending_release {
	FMOD_SOUND* snd;
	FMOD_DSP* dsp;
	FMOD_CHANNEL* ch;
};
static std::vector<tga_pending_release> g_tga_pending;

/* Every spatialiser currently attached to a live channel.
 *
 * MEASURED: 310 created, 300 released. The ten missing were the sounds still
 * playing when the engine shut down - their DSPs are held by the sound
 * objects, never enter the pending list, and FMOD_System_Close destroys them
 * WITHOUT invoking a plugin's release callback, so their state objects
 * leaked. Harmless at process end, but the engine can be shut down and
 * re-initialised in one process and then it leaks per cycle - and
 * "mostly released" is not a lifetime anyone can reason about later.
 *
 * Game thread only. The DSP release callback was measured running on the game
 * thread as well (same thread id across every route, zero on another), so
 * this list needs no synchronisation - and that measurement is also what
 * makes an effect pool possible without a lock. */
struct tga_live_dsp { FMOD_DSP* dsp; FMOD_CHANNEL* ch; };
static std::vector<tga_live_dsp> g_tga_live_dsps;

static unsigned int g_tga_live_at_shutdown = 0;
static unsigned int tga_live_at_shutdown() { return g_tga_live_at_shutdown; }
static unsigned int tga_live_now() { return (unsigned int)g_tga_live_dsps.size(); }

static void tga_live_dsp_add(FMOD_DSP* d, FMOD_CHANNEL* c) {
	if (d) g_tga_live_dsps.push_back(tga_live_dsp{ d, c });
}
static void tga_live_dsp_remove(FMOD_DSP* d) {
	if (!d) return;
	for (size_t i = 0; i < g_tga_live_dsps.size(); i++) {
		if (g_tga_live_dsps[i].dsp == d) { g_tga_live_dsps.erase(g_tga_live_dsps.begin() + i); return; }
	}
}

/* FMOD REQUIRES System::update() PERIODICALLY, and nothing was calling it.
 *
 * MEASURED on a real device: 310 spatialisers created, ZERO released. Every
 * positioned play() leaked an IPLBinauralEffect, an IPLDirectEffect, three
 * audio buffers, a state object and an FMOD DSP. At this game's retrigger
 * rate that is about forty leaks a second.
 *
 * FMOD_DSP_Release does not destroy immediately when the DSP is still in the
 * graph; the destruction - and therefore our release callback, which frees the
 * Steam Audio state - is deferred to System::update(). Offline this never
 * showed, because tga_render() calls update() on every block. On a device
 * nobody did. Third time an offline test has been blind to something: it
 * cannot see thread timing, it cannot see a device-paced fade, and it cannot
 * see a missing update.
 *
 * Two mechanisms, deliberately:
 *   tga_update()  the explicit per-frame hook, which is FMOD's actual
 *                 contract and what the game will call from its loop
 *   here         a safety net, so a game that forgets cannot leak - the
 *                 drain already runs from load, play and close
 *
 * Called only from game-thread paths. Never from the DSP callback. */
static void tga_system_update() {
	if (g_tga_system) FMOD_System_Update(g_tga_system);
}

static void tga_drain_pending(bool zorla) {
	if (!g_tga_system) { g_tga_pending.clear(); return; }
	/* Deferred destruction runs here, which is what lets the loop below see a
	channel as finished and what makes the release callbacks fire at all.
	
	DEVICE ONLY. In NRT, update() also ADVANCES THE MIXER, so calling it from
	the drain made every play(), load() and close() render a block - which
	shifted where the audio sits in an offline render and broke a test that
	assumed the first 150 ms was already playing. Offline does not need the
	safety net anyway: tga_render calls update() on every block. */
	if (!g_tga_nrt) FMOD_System_Update(g_tga_system);
	for (size_t i = 0; i < g_tga_pending.size(); ) {
		bool bitti = zorla;
		if (!bitti) {
			FMOD_BOOL p = 0;
			if (!g_tga_pending[i].ch) bitti = true;
			else if (FMOD_Channel_IsPlaying(g_tga_pending[i].ch, &p) != FMOD_OK || !p) bitti = true;
		}
		if (bitti) {
			if (g_tga_pending[i].snd) FMOD_Sound_Release(g_tga_pending[i].snd);
			if (g_tga_pending[i].dsp) FMOD_DSP_Release(g_tga_pending[i].dsp);
			g_tga_pending.erase(g_tga_pending.begin() + i);
		} else {
			i++;
		}
	}
	/* A forced drain runs at shutdown, and the releases it just issued are
	themselves deferred. Without one more update those callbacks never fire:
	measured 300 of 310 released, the missing ten being the sounds that were
	still playing. FMOD_System_Close would then destroy the DSPs without our
	callback, leaking their state objects - harmless at process end, but
	"mostly released" is not a lifetime anyone can reason about later. */
	if (zorla && g_tga_system) FMOD_System_Update(g_tga_system);
}

/* One init path for both the real device and the offline renderer, so the two
cannot drift apart. A test that ran through a different init than the game
would be measuring a different engine. */
static bool tga_engine_init_ex(FMOD_OUTPUTTYPE cikis, const char* wav) {
	if (g_tga_system) return true;
	if (FMOD_System_Create(&g_tga_system, FMOD_VERSION) != FMOD_OK) {
		g_tga_system = nullptr;
		return false;
	}
	g_tga_nrt = (cikis == FMOD_OUTPUTTYPE_WAVWRITER_NRT || cikis == FMOD_OUTPUTTYPE_NOSOUND_NRT);
	if (FMOD_System_SetOutput(g_tga_system, cikis) != FMOD_OK) {
		FMOD_System_Release(g_tga_system);
		g_tga_system = nullptr;
		return false;
	}
	/* The 512 here is MAXCHANNELS, not the block size. The block size is read
	back below with GetDSPBufferSize, and it is read rather than assumed
	because every Steam Audio effect is created for that many samples:
	guessing it would mean every effect in the engine is built for the wrong
	frame length. */
	if (g_tga_software_channels > 0 &&
		FMOD_System_SetSoftwareChannels(g_tga_system, g_tga_software_channels) != FMOD_OK) {
		FMOD_System_Release(g_tga_system);
		g_tga_system = nullptr;
		return false;
	}
	if (FMOD_System_Init(g_tga_system, g_tga_max_channels, FMOD_INIT_NORMAL, (void*)wav) != FMOD_OK) {
		FMOD_System_Release(g_tga_system);
		g_tga_system = nullptr;
		return false;
	}
	FMOD_System_GetSoftwareFormat(g_tga_system, &g_tga_rate, nullptr, nullptr);
	unsigned int blocksize = 0;
	int numblocks = 0;
	FMOD_System_GetDSPBufferSize(g_tga_system, &blocksize, &numblocks);
	g_tga_block = (int)blocksize;
	g_tga_generation++;
	/* Steam Audio is brought up with the engine, from the engine's real rate
	and block size. If it cannot be created the whole init fails: an engine
	that came up without a spatialiser would play everything flat and the only
	symptom would be "the HRTF stopped working", with no error anywhere. */
	if (!tga_phonon_init(g_tga_rate, g_tga_block)) {
		FMOD_System_Close(g_tga_system);
		FMOD_System_Release(g_tga_system);
		g_tga_system = nullptr;
		g_tga_rate = 0;
		g_tga_block = 0;
		return false;
	}
	return true;
}

static bool tga_engine_init() {
	return tga_engine_init_ex(FMOD_OUTPUTTYPE_AUTODETECT, nullptr);
}

/* Fades the master bus to silence before the engine goes away.
 *
 * MEASURED: shutting down while a sound played left a 0.4826 jump to zero at
 * exactly the moment shutdown was called, where the signal's own largest
 * legitimate per-sample change was 0.0484 - ten times the maximum, the same
 * defect class as an unfaded stop. The user reported this on the previous
 * engine as a pop when the game closed.
 *
 * This is a fade on the MASTER group, which is the one and only thing ever
 * attached there, and it is torn down immediately afterwards - the empty
 * master rule in the header comment is about the signal path of a RUNNING
 * engine, and this is the engine ending.
 *
 * The loop both advances the mixer and sleeps, and the two have DIFFERENT
 * stopping conditions, which a first version got wrong.
 *
 * In NRT nothing is mixed until update() is called, so the fade needs enough
 * update() calls to cover its length in samples. On a real device update()
 * renders nothing toward the fade - the mixer thread does that on its own -
 * so only wall-clock time matters, and it needs the fade length PLUS the
 * depth of the output buffer, because samples already queued ahead of the
 * fade still have to drain through the DAC.
 *
 * The first version derived the iteration count from NRT block arithmetic
 * alone: 480 fade samples / 512 per block + 2 = two iterations, 4 ms of
 * sleep for a 10 ms fade, with an output buffer tens of milliseconds deep.
 * Offline it passed, because two update() calls render 1024 samples; on a
 * device the engine closed about 40% into the fade and the user's reported
 * pop would have survived. No offline test can see that, which is why both
 * conditions are now computed and the loop runs until BOTH are satisfied.
 */
static void tga_master_fade_out(int ms) {
	if (!g_tga_system || g_tga_rate <= 0 || ms <= 0) return;
	FMOD_CHANNELGROUP* master = nullptr;
	if (FMOD_System_GetMasterChannelGroup(g_tga_system, &master) != FMOD_OK || !master) return;
	unsigned long long clock = 0;
	if (FMOD_ChannelGroup_GetDSPClock(master, &clock, nullptr) != FMOD_OK) return;
	const unsigned long long n =
		(unsigned long long)g_tga_rate * (unsigned long long)ms / 1000ULL;
	FMOD_ChannelGroup_AddFadePoint(master, clock, 1.0f);
	FMOD_ChannelGroup_AddFadePoint(master, clock + n, 0.0f);
	/* NRT condition: enough update() calls to render the fade. */
	int blok_adim = 2;
	if (g_tga_block > 0) blok_adim = (int)(n / (unsigned long long)g_tga_block) + 2;

	/* Device condition: the fade length plus the output buffer depth, in
	wall-clock milliseconds. The buffer depth is read rather than assumed. */
	unsigned int tampon = 0;
	int tampon_adet = 0;
	FMOD_System_GetDSPBufferSize(g_tga_system, &tampon, &tampon_adet);
	int gecikme_ms = 0;
	if (g_tga_rate > 0 && tampon > 0 && tampon_adet > 0)
		gecikme_ms = (int)(1000.0 * (double)tampon * (double)tampon_adet / (double)g_tga_rate);
	int duvar_ms = ms + gecikme_ms + 5;

	/* ONE condition applies, not both. Running both to completion made the
	offline renderer produce the DEVICE's wall-clock worth of blocks - about a
	second of trailing silence - which pushed every level measurement's
	trailing window into the fade and broke a test that had been correct. */
	if (g_tga_nrt) {
		for (int i = 0; i < blok_adim; i++) FMOD_System_Update(g_tga_system);
		return;
	}
	const int bekle_ms = 1;
	int gecen_ms = 0;
	while (gecen_ms < duvar_ms) {
		FMOD_System_Update(g_tga_system);
		std::this_thread::sleep_for(std::chrono::milliseconds(bekle_ms));
		gecen_ms += bekle_ms;
		/* Hard ceiling: a shutdown must never hang, whatever the clock does. */
		if (gecen_ms > 500) break;
	}
}

static void tga_engine_shutdown() {
	if (!g_tga_system) return;
	tga_master_fade_out(10);
	/* Force-release anything still waiting on a fade: FMOD_System_Close would
	invalidate those sounds and the pending entries would dangle. */
	tga_drain_pending(true);
	/* Release what is still attached, BEFORE Close takes it away silently. */
	g_tga_live_at_shutdown = (unsigned int)g_tga_live_dsps.size();
	/* DETACH FIRST. Measured: FMOD_DSP_Release on a DSP still attached to a
	playing channel does not destroy it even after an update - FMOD keeps it
	while it is in the graph, and the destruction then happens inside
	FMOD_System_Close, which does not invoke a plugin release callback. The
	channel has to be taken out of the picture first. */
	for (size_t i = 0; i < g_tga_live_dsps.size(); i++) {
		if (g_tga_live_dsps[i].ch) FMOD_Channel_Stop(g_tga_live_dsps[i].ch);
		if (g_tga_live_dsps[i].ch && g_tga_live_dsps[i].dsp)
			FMOD_Channel_RemoveDSP(g_tga_live_dsps[i].ch, g_tga_live_dsps[i].dsp);
		if (g_tga_live_dsps[i].dsp) FMOD_DSP_Release(g_tga_live_dsps[i].dsp);
	}
	g_tga_live_dsps.clear();
	FMOD_System_Update(g_tga_system);
	FMOD_System_Close(g_tga_system);
	FMOD_System_Release(g_tga_system);
	g_tga_system = nullptr;
	g_tga_rate = 0;
	g_tga_block = 0;
	g_tga_nrt = false;
	/* After FMOD, because a DSP callback can still be running until the system
	is closed and it reads these objects. */
	tga_phonon_shutdown();
}

/* What FMOD thinks is playing, and how much of that it has virtualised.
 *
 * The system is initialised with 512 maxchannels, so a stress test that asks
 * for more has to be able to see what FMOD did about it rather than guessing
 * from silence. */
static int tga_playing_channels() {
	if (!g_tga_system) return 0;
	int n = 0;
	FMOD_System_GetChannelsPlaying(g_tga_system, &n, nullptr);
	return n;
}
static int tga_real_channels() {
	if (!g_tga_system) return 0;
	int n = 0, gercek = 0;
	FMOD_System_GetChannelsPlaying(g_tga_system, &n, &gercek);
	return gercek;
}

/* FMOD'S OWN CPU LOAD, and why it matters more than it looks.
 *
 * The user hears a buzz in the MIDDLE of a steady tone with many sources -
 * start and end clean. That is the signature of the mixer missing its
 * real-time deadline: an underrun produces repeated short gaps, which read as
 * a rattle rather than a single click.
 *
 * AN OFFLINE RENDER CAN NEVER SHOW THIS. In NRT there is no deadline; the
 * mixer always keeps up by definition. That is the sixth thing today the
 * offline path has been blind to - and this one is the very artefact class
 * the whole hunt started from. The previous engine's crackle was chased for
 * hours without ever reading this number.
 *
 * dsp is the share of the mixer budget spent in DSP processing. Near or above
 * 100 means the mixer cannot finish a block in time and the output will have
 * gaps. update is the game-thread cost of System::update. */
static double tga_cpu_dsp() {
	if (!g_tga_system) return 0.0;
	FMOD_CPU_USAGE u{};
	if (FMOD_System_GetCPUUsage(g_tga_system, &u) != FMOD_OK) return 0.0;
	return (double)u.dsp;
}
static double tga_cpu_update() {
	if (!g_tga_system) return 0.0;
	FMOD_CPU_USAGE u{};
	if (FMOD_System_GetCPUUsage(g_tga_system, &u) != FMOD_OK) return 0.0;
	return (double)u.update;
}
static double tga_cpu_stream() {
	if (!g_tga_system) return 0.0;
	FMOD_CPU_USAGE u{};
	if (FMOD_System_GetCPUUsage(g_tga_system, &u) != FMOD_OK) return 0.0;
	return (double)u.stream;
}

static bool tga_available() { return g_tga_system != nullptr; }
static int tga_sample_rate() { return g_tga_rate; }
static int tga_block_size() { return g_tga_block; }
