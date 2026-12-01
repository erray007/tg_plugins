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

/* HRTF volume normalisation.
 *
 * MEASURED with a listener rotating in place - distance unchanged, nothing
 * moving, so only the balance should change. Total energy across both ears,
 * over the steady middle of the rotation:
 *
 *     440 Hz tone    NONE 1.49 dB    RMS 1.53 dB
 *     pink noise     NONE 3.43 dB    RMS 2.18 dB
 *
 * So for a tone the level is near enough constant and the whole effect is a
 * trade between the two ears; for a broadband source there is 3.4 dB of
 * direction-dependent total energy and RMS normalisation recovers about half
 * of it. Some swing is correct in any case - a real head does attenuate the
 * far ear more than it boosts the near one - so this is a preference, not a
 * defect being patched.
 *
 * A FIRST MEASUREMENT HERE REPORTED 5.52 dB AND WAS WRONG: the analysis
 * window ran past the end of the rotation and into the master fade-out that
 * shutdown performs, so a deliberate fade to silence was being counted as
 * direction-dependent level. The numbers above exclude the first 350 ms (the
 * file's fade-in and the direct effect's gain ramp) and the last 500 ms (the
 * shutdown fade). Anything measuring LEVEL across a render has to exclude
 * both ends; a balance measurement does not, because a fade attenuates both
 * channels equally and the ratio survives it.
 *
 * The trade is real either way: the level differences between directions are
 * themselves a direction cue, and flattening them removes the cue along with
 * the variation. legacy_sound, which sounded clean in this game, uses NONE,
 * so that is the default and the decision belongs to the ear.
 *
 * Read at init: the HRTF object is built once, so a change takes effect on
 * the next engine init. */
static bool g_tga_hrtf_rms = false;

static void tga_set_hrtf_rms(bool rms) { g_tga_hrtf_rms = rms; }
static bool tga_get_hrtf_rms() { return g_tga_hrtf_rms; }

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
	hs.normType = g_tga_hrtf_rms ? IPL_HRTFNORMTYPE_RMS : IPL_HRTFNORMTYPE_NONE;
	if (iplHRTFCreate(g_tga_ipl, &g_tga_ipl_settings, &hs, &g_tga_hrtf) != IPL_STATUS_SUCCESS) {
		iplContextRelease(&g_tga_ipl);
		g_tga_ipl = nullptr;
		g_tga_hrtf = nullptr;
		g_tga_ipl_settings = IPLAudioSettings{};
		return false;
	}
	return true;
}

/* Defined in tga_scene.h and tga_sim.h, which include this file. */
static void tga_scene_release_phonon();
static void tga_sim_stop();

static void tga_phonon_shutdown() {
	/* The reflection thread is joined and the simulator released before the
	scene: a run traces the scene's meshes. tga_engine_shutdown already did
	this; repeated here so no path can release the scene under a live thread. */
	tga_sim_stop();
	/* The scene and its meshes belong to the context, so they go next. The
	box definitions survive for the next context. */
	tga_scene_release_phonon();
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
