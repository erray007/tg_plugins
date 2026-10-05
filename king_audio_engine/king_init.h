#pragma once
/* king_init.h - Initialization / Shutdown */

#include "king_common.h"
#include "king_hrtf.h"

// ============================================================================
// Initialization / Shutdown
// ============================================================================

static bool init_phonon() {
	if (g_phonon_context) return true;

	IPLContextSettings ctx_settings{};
	ctx_settings.version = STEAMAUDIO_VERSION;
	if (iplContextCreate(&ctx_settings, &g_phonon_context) != IPL_STATUS_SUCCESS)
		return false;

	int sample_rate = 0;
	unsigned int buffer_length = 0;
	FMOD_System_GetSoftwareFormat(g_system, &sample_rate, nullptr, nullptr);
	FMOD_System_GetDSPBufferSize(g_system, &buffer_length, nullptr);

	g_phonon_audio_settings.samplingRate = sample_rate;
	g_phonon_audio_settings.frameSize = (IPLint32)buffer_length;

	IPLHRTFSettings hrtf_settings{};
	hrtf_settings.type = IPL_HRTFTYPE_DEFAULT;
	hrtf_settings.volume = 1.0f;
	hrtf_settings.normType = IPL_HRTFNORMTYPE_NONE;

	if (iplHRTFCreate(g_phonon_context, &g_phonon_audio_settings, &hrtf_settings, &g_phonon_hrtf) != IPL_STATUS_SUCCESS) {
		iplContextRelease(&g_phonon_context);
		g_phonon_context = nullptr;
		return false;
	}

	return true;
}

static void shutdown_phonon() {
	if (g_phonon_hrtf) { iplHRTFRelease(&g_phonon_hrtf); g_phonon_hrtf = nullptr; }
	if (g_phonon_context) { iplContextRelease(&g_phonon_context); g_phonon_context = nullptr; }
}

static bool king_init() {
	if (g_initialized) return true;

	FMOD_RESULT result = FMOD_System_Create(&g_system, FMOD_VERSION);
	if (result != FMOD_OK) return false;

	// Setting KING_AUDIO_RECORD to a file name writes the engine's output to that
	// wav instead of playing it. Nothing in the game does this; it exists because
	// "it crackles" is otherwise impossible to chase - no ordinary machine can
	// capture its own output, and a fault that lives in the mix cannot be found
	// by reading the code. With a recording the clicks can be located to the
	// sample and traced back to what produced them.
	const char* record_to = getenv("KING_AUDIO_RECORD");
	if (record_to && *record_to) FMOD_System_SetOutput(g_system, FMOD_OUTPUTTYPE_WAVWRITER);

	FMOD_System_SetSoftwareChannels(g_system, 512);
	// Pin the mixer to 48 kHz: voice chat and the microphone run at opus-native
	// 48 kHz, and leaving the rate to the device default (often 44.1 kHz) forces
	// a resample of every voice buffer plus a capture/playback clock mismatch
	// that drifts the push-stream cursors apart over time.
	FMOD_System_SetSoftwareFormat(g_system, 48000, FMOD_SPEAKERMODE_DEFAULT, 0);
	FMOD_ADVANCEDSETTINGS settings;
	memset(&settings, 0, sizeof(settings));
	settings.cbSize = sizeof(settings);
	// SPLINE, not LINEAR. Everything the mixer plays that is not already at
	// 48 kHz has to be resampled, and linear interpolation is the cheapest and
	// worst way to do it: it is a two-point fit, so it both rolls off the top
	// end and folds what it cannot represent back down into the audible band as
	// inharmonic tones. Measured on this engine with a pure 1 kHz sine stored
	// twice, once at 48 kHz (no resampling) and once at 44.1 kHz:
	//
	//     48.0 kHz source, LINEAR    worst spurious tone  -93.8 dB
	//     44.1 kHz source, LINEAR    worst spurious tone  -65.4 dB at 4.9 kHz
	//
	// 28 dB of rubbish that only appears on files whose rate differs from the
	// mixer's, which is most game audio - 44.1 kHz is what nearly every sound
	// library ships. It is heard as a thin, gritty edge on anything bright.
	// SPLINE is FMOD's own default and its highest-quality option; the cost is
	// a few percent of one core across the whole mix.
	settings.resamplerMethod = FMOD_DSP_RESAMPLER_SPLINE;
	FMOD_System_SetAdvancedSettings(g_system, &settings);

	// FMOD_INIT_CLIP_OUTPUT: keep the master output inside [-1, 1].
	//
	// Sounds add up. Measured on this engine, eight uncorrelated sounds at full
	// volume leave the master bus peaking at 1.53 and sixteen at 3.07 - three
	// times full scale. FMOD does not clamp by default, so those samples go to
	// the driver as they are and whatever is downstream deals with them: some
	// devices wrap, some clip harshly, and Windows' own processing can pull the
	// level around, which is heard as a busy scene sounding quieter, dirtier and
	// wobbling up and down as sounds start and stop.
	//
	// Clipping at the engine is not a fix for a mix that is too hot - the volume
	// staging below is - but it stops the worst of it becoming something
	// unpredictable outside the engine.
	result = FMOD_System_Init(g_system, 512, FMOD_INIT_CLIP_OUTPUT, (void*)record_to);
	if (result != FMOD_OK) {
		FMOD_System_Release(g_system);
		g_system = nullptr;
		return false;
	}

	FMOD_System_Set3DSettings(g_system, 1.0f, 1.0f, 1.0f);

	// Everything that schedules a ramp on the DSP clock needs this; see the note
	// on g_mix_block in king_common.h.
	{
		unsigned int blocksize = 0;
		if (FMOD_System_GetDSPBufferSize(g_system, &blocksize, nullptr) == FMOD_OK && blocksize > 0)
			g_mix_block = blocksize;
	}

	init_phonon();
	init_hrtf_dsp_desc();

	// Master EQ: three_eq on master channel group, default bass=-20dB
	{
		FMOD_CHANNELGROUP* master = nullptr;
		FMOD_System_GetMasterChannelGroup(g_system, &master);
		if (master) {
			FMOD_System_CreateDSPByType(g_system, FMOD_DSP_TYPE_THREE_EQ, &g_master_eq);
			if (g_master_eq) {
				// Crossover frequencies matched to BASS library defaults
				FMOD_DSP_SetParameterFloat(g_master_eq, FMOD_DSP_THREE_EQ_LOWCROSSOVER, 250.0f);
				FMOD_DSP_SetParameterFloat(g_master_eq, FMOD_DSP_THREE_EQ_HIGHCROSSOVER, 4000.0f);
				FMOD_DSP_SetParameterFloat(g_master_eq, FMOD_DSP_THREE_EQ_LOWGAIN, 0.0f);
				FMOD_DSP_SetParameterFloat(g_master_eq, FMOD_DSP_THREE_EQ_MIDGAIN, 0.0f);
				FMOD_DSP_SetParameterFloat(g_master_eq, FMOD_DSP_THREE_EQ_HIGHGAIN, 0.0f);
				// At the head, so it runs after the fader. The limiter is added at
				// the head afterwards and therefore ends up ahead of the EQ,
				// which is the right way round: the limiter has to see the EQ's
				// output, or a bass boost could push the mix back over full scale
				// after the limiter had already passed it.
				FMOD_ChannelGroup_AddDSP(master, FMOD_CHANNELCONTROL_DSP_HEAD, g_master_eq);
			}
			// A limiter on the master bus, last thing the mix passes through.
			//
			// Clipping alone is not enough: a mix measured at three times full
			// scale, hard-clipped, is still a broken mix. The limiter holds the
			// peaks down instead of squaring them off, so a busy moment gets
			// quieter for as long as it is busy rather than distorting.
			//
			// The settings matter more than its presence. A limiter that reacts
			// quickly and lets go quickly is exactly what "the sound wobbles up
			// and down" describes - the pumping is the limiter itself. So the
			// ceiling sits just under full scale and the release is long enough
			// (1 s) that the gain moves slowly and stays out of the way; with
			// only one or two sounds playing it never engages at all.
			FMOD_System_CreateDSPByType(g_system, FMOD_DSP_TYPE_LIMITER, &g_master_limiter);
			if (g_master_limiter) {
				// -0.5 dB: leaves headroom for the reconstruction filter in the
				// DAC, which can overshoot slightly above a 0 dB digital peak.
				FMOD_DSP_SetParameterFloat(g_master_limiter, FMOD_DSP_LIMITER_CEILING, -0.5f);
				FMOD_DSP_SetParameterFloat(g_master_limiter, FMOD_DSP_LIMITER_RELEASETIME, 1000.0f);
				// No make-up gain: this is a safety net, not a loudness stage.
				FMOD_DSP_SetParameterFloat(g_master_limiter, FMOD_DSP_LIMITER_MAXIMIZERGAIN, 0.0f);
				// Link the channels. Unlinked, the limiter ducks each side on its
				// own, so a burst of fire from the left pulls the left channel
				// down while the right stays put - the image slides across the
				// head and springs back with every burst. In a game played
				// entirely by direction that is not a cosmetic problem: it makes
				// a weapon sound like it is moving when it is not.
				//
				// MODE is a BOOL parameter. SetParameterFloat and SetParameterInt
				// are both silently ignored on it - they return OK and the value
				// stays 0 - so it has to be set with SetParameterBool.
				FMOD_DSP_SetParameterBool(g_master_limiter, FMOD_DSP_LIMITER_MODE, true);
				// DSP_TAIL is not "last in the chain" - on a channel group the tail
				// is the INPUT end, so a DSP added there runs BEFORE the group's
				// own fader and before anything added earlier. The limiter has to
				// sit at the head to be the last thing the mix passes through;
				// added at the tail it was limiting the signal before the fader
				// and the peaks measured after it were untouched.
				FMOD_ChannelGroup_AddDSP(master, FMOD_CHANNELCONTROL_DSP_HEAD, g_master_limiter);
			}
		}
	}

	/* NaN/Inf ve devasa deger temizleyici. DSP_TAIL'e takiliyor (girislerin
	toplandigi uc), yani EQ ve limiter'dan ONCE kosuyor. Ilk surum DSP_HEAD
	kullaniyordu ve limiter'dan SONRA kosup zaten kisilmis ciktiyi goruyordu --
	sessizce hicbir seyi yakalamiyordu. Gerekcesi ve olculen belirtiler
	king_sanitize.h'de. */
	king_sanitize_attach();

	g_initialized = true;
	// std::atexit(king_atexit); // Loader Lock Deadlock on exit!
	return true;
}

static void king_shutdown() {
	if (!g_initialized) return;

	env_shutdown();

	if (g_default_pack) { g_default_pack->release(); g_default_pack = nullptr; }

	{
		FMOD_CHANNELGROUP* master = nullptr;
		if (g_system) FMOD_System_GetMasterChannelGroup(g_system, &master);
		if (g_master_limiter) {
			if (master) FMOD_ChannelGroup_RemoveDSP(master, g_master_limiter);
			FMOD_DSP_Release(g_master_limiter);
			g_master_limiter = nullptr;
		}
		if (g_master_eq) {
			if (master) FMOD_ChannelGroup_RemoveDSP(master, g_master_eq);
			FMOD_DSP_Release(g_master_eq);
			g_master_eq = nullptr;
		}
	}

	// Nothing is going to advance the clock after this, so anything still waiting
	// on a fade is freed now.
	king_flush_pending_releases(true);

	if (g_system) {
		FMOD_System_Close(g_system);
		FMOD_System_Release(g_system);
		g_system = nullptr;
	}

	shutdown_phonon();

	g_initialized = false;
}

static void king_atexit() { king_shutdown(); }

// Ramps the master bus to silence and waits for it to actually be heard.
//
// Returns once the ramp has been mixed AND pushed through FMOD's output
// buffering, so it is safe to close the system straight afterwards.
static void king_master_fade_out(float fade_ms) {
	if (!g_system) return;
	if (fade_ms <= 0.0f) return;
	if (fade_ms > 2000.0f) fade_ms = 2000.0f;
	FMOD_CHANNELGROUP* master = nullptr;
	FMOD_System_GetMasterChannelGroup(g_system, &master);
	if (!master) return;
	int rate = 48000;
	FMOD_System_GetSoftwareFormat(g_system, &rate, nullptr, nullptr);
	if (rate <= 0) rate = 48000;
	unsigned long long clock = 0;
	if (FMOD_ChannelGroup_GetDSPClock(master, &clock, nullptr) != FMOD_OK) return;
	// One mixer block of headroom, the same rule every other ramp here follows:
	// a fade point level with the clock reading can already be behind the mixer.
	unsigned long long start = clock + g_mix_block;
	unsigned long long len = (unsigned long long)((double)rate * (double)fade_ms / 1000.0);
	if (len < 1) len = 1;
	FMOD_ChannelGroup_RemoveFadePoints(master, 0, (unsigned long long)-1);
	FMOD_ChannelGroup_AddFadePoint(master, start, 1.0f);
	FMOD_ChannelGroup_AddFadePoint(master, start + len, 0.0f);
	// Waiting for the ramp itself is not enough: FMOD hands the driver several
	// blocks ahead of what the speaker is playing, so returning as soon as the
	// ramp is mixed would still leave it sitting in that buffer when the system
	// is closed - which is the cut this exists to prevent. Four blocks is FMOD's
	// default buffer count, plus one for the headroom above.
	double total_ms = 1000.0 * (double)(g_mix_block * 5 + len) / (double)rate;
	// Plain sleep rather than nvgt_wait: this also runs from the engine's
	// shutdown callback, where the script runtime is already being torn down.
	for (double waited = 0.0; waited < total_ms; waited += 5.0) {
		FMOD_System_Update(g_system);
		std::this_thread::sleep_for(std::chrono::milliseconds(5));
	}
}
