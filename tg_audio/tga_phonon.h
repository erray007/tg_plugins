/* Steam Audio context and HRTF ownership.
 *
 * This file knows nothing about FMOD. It owns the phonon objects and the audio
 * settings that every effect is created with.
 *
 * The frame size and sampling rate come from the engine's real values, never
 * from a constant. Every effect is built for exactly these two numbers, so a
 * guessed value would mean every effect in the engine is built for the wrong
 * frame length or the wrong rate - and that failure is silent. It does not
 * return an error; it produces wrong audio. 06_phonon_init pins both
 * equalities for that reason.
 */

#pragma once
#include <phonon.h>

IPLContext g_tga_ipl = nullptr;
IPLHRTF g_tga_hrtf = nullptr;
IPLAudioSettings g_tga_ipl_settings{};

static bool tga_phonon_init(int rate, int frame) {
	if (g_tga_ipl) return true;
	if (rate <= 0 || frame <= 0) return false;

	IPLContextSettings cs{};
	cs.version = STEAMAUDIO_VERSION;
	if (iplContextCreate(&cs, &g_tga_ipl) != IPL_STATUS_SUCCESS) {
		g_tga_ipl = nullptr;
		return false;
	}

	g_tga_ipl_settings.samplingRate = rate;
	g_tga_ipl_settings.frameSize = frame;

	IPLHRTFSettings hs{};
	hs.type = IPL_HRTFTYPE_DEFAULT;
	hs.volume = 1.0f;
	/* No normalisation: the raw HRIR is used. legacy_sound, which sounded
	clean in this game, does the same. Normalisation would flatten the level
	differences between directions, and those differences are a direction cue
	in a game played entirely by ear. */
	hs.normType = IPL_HRTFNORMTYPE_NONE;
	if (iplHRTFCreate(g_tga_ipl, &g_tga_ipl_settings, &hs, &g_tga_hrtf) != IPL_STATUS_SUCCESS) {
		iplContextRelease(&g_tga_ipl);
		g_tga_ipl = nullptr;
		g_tga_hrtf = nullptr;
		g_tga_ipl_settings = IPLAudioSettings{};
		return false;
	}
	return true;
}

static void tga_phonon_shutdown() {
	if (g_tga_hrtf) iplHRTFRelease(&g_tga_hrtf);
	if (g_tga_ipl) iplContextRelease(&g_tga_ipl);
	g_tga_hrtf = nullptr;
	g_tga_ipl = nullptr;
	/* Cleared so a stale frame size cannot be read after shutdown and so a
	second init rebuilds from the engine's real values rather than inheriting
	the first session's. */
	g_tga_ipl_settings = IPLAudioSettings{};
}

static bool tga_phonon_ready() { return g_tga_ipl != nullptr && g_tga_hrtf != nullptr; }
static int tga_phonon_frame_size() { return g_tga_ipl_settings.frameSize; }
static int tga_phonon_sample_rate() { return g_tga_ipl_settings.samplingRate; }
