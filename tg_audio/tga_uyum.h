#pragma once

/* COMPATIBILITY LAYER: the rest of the API the game compiles against.
 *
 * Found by compiling the game, not by reading it. That is the whole value of
 * the stub-first plan the user set: one compile produced thirty distinct
 * missing symbols in four clean groups, where reading 208 files would have
 * missed some and invented others.
 *
 * REAL, because the behaviour maps cleanly onto what the engine already does:
 *   set_position with nine arguments  -- king takes the listener AND the
 *     source in one call; tga has them separate, so this sets both. The game
 *     calls it on every moving source, every frame, so a stub here would mean
 *     nothing moves.
 *   master volume -- the master bus exists; this is its gain.
 *   loaded_filename -- the sound already keeps its path.
 *
 * STUBS, because they need a design of their own:
 *   sound_environment_*  walls, materials and occlusion. The game's rooms,
 *     doors and submaps all feed this, so until it is written the world will
 *     sound open everywhere - audible as a missing feature, not as a fault.
 *
 * DIAGNOSTIC COUNTERS, which are a different thing again: king_peak_seen,
 * king_iraksama_*, king_clamped_*, king_nonfinite_*, king_hrtf_*_peak and the
 * rest exist only to feed the measurement tools written during the old
 * engine's crackle hunt (ses_izleme.nvgt, ses_ab.nvgt, client/tools/zz_*).
 * They are not game features. They answer with zeros so those tools compile
 * and run, and they are NOT counted as stubs - a counter nobody promised to
 * implement would otherwise sit in the stub report forever, making the report
 * useless for the question it exists to answer. */

#include <string>

/* ---- master volume: real, and a PERCENTAGE not decibels ----
 *
 * king_microphone.h:43 states the scale: "0 = silent, 100 = normal, 200 = 2x
 * amplified", clamped to 0..100 with gain = v / 100. It is NOT dB, unlike the
 * per-sound volume on the same engine - an inconsistency that belongs to the
 * old API, but the game was written against it and the game is what has to
 * keep working.
 *
 * Reading it as dB is what made the menu sounds explode: the game holds
 * game_volume = 100 (client_globals.nvgt:26) and calls this every frame from
 * the main loop (mainloop.nvgt:155), so the master bus was being set to
 * 10^(100/20) = 100000x gain. The getter returns the percentage too, because
 * the game reads it back, subtracts one and writes it again
 * (mainloop.nvgt:777) - a getter in the wrong unit would walk the volume away
 * on every keypress.
 *
 * The clamp is the part that matters. king cannot amplify through here, and
 * neither can this. */
static float g_tga_master_pct = 100.0f;

static float tga_get_master_volume() { return g_tga_master_pct; }
static void tga_set_master_volume(float pct) {
	if (pct < 0.0f) pct = 0.0f;
	if (pct > 100.0f) pct = 100.0f;
	g_tga_master_pct = pct;
	if (!g_tga_system) return;
	FMOD_CHANNELGROUP* master = nullptr;
	if (FMOD_System_GetMasterChannelGroup(g_tga_system, &master) != FMOD_OK || !master) return;
	FMOD_ChannelGroup_SetVolume(master, pct / 100.0f);
}

/* ---- set_position with listener and source: real ----
 *
 * pan_step and volume_step are ignored on purpose. They are the old pool's
 * manual panning controls, and this engine positions by HRTF - stepping a pan
 * value on top of a binaural image is what the previous engine did and what
 * this one was written to replace. Counted, so if the game turns out to depend
 * on them it shows up rather than being silently dropped. */
/* ROTATION ARRIVES IN DEGREES. king takes degrees and converts internally
 * (king_sound.h:393, `float rad = deg2rad(rotation)`), while this engine works
 * in radians, so the adapter converts and the engine keeps its own unit - the
 * twenty-two tests are written in radians and the game is written in degrees,
 * and neither should have to change for the other.
 *
 * MEASURED BY THE USER: facing 315, a source that should have been in front
 * fell to his hard left. 315 read as radians is 315 - 50*2pi = 0.841 rad =
 * 48 degrees, so the listener faced 48 instead of 315 and a source at 315
 * landed 267 degrees round - which is hard left. The arithmetic matches the
 * report exactly, which is what made it worth fixing before measuring
 * anything else.
 *
 * The axis convention needed no change: king builds its ahead vector as
 * {sin(rad), cos(rad), 0} with up {0,0,1}, which is identical to this
 * engine's. Only the unit differed - and getting the unit right while
 * leaving the handedness wrong would have looked like a fix and not been one. */
static bool tga_sound_set_position9(tga_sound* s,
	float lx, float ly, float lz, float sx, float sy, float sz,
	float rotation, float pan_step, float volume_step) {
	if (!s) return false;
	tga_set_listener(lx, ly, lz, rotation * 0.01745329251994329577);
	s->set_position(sx, sy, sz);
	/* Stored before the position would be read by the mixer anyway, but the
	order matters for a sound that is already playing: the DSP reads both from
	the same snapshot, so writing the scalars after the position means one
	block can see the new place with the old law. A block is 10.7 ms and the
	law is continuous either way, so this is a seam rather than a step - noted
	because it is the kind of thing that is invisible until it is not. */
	if (s->space) {
		s->space->pan_step.store(pan_step, std::memory_order_relaxed);
		s->space->volume_step.store(volume_step, std::memory_order_relaxed);
	}
	return true;
}

static std::string tga_sound_loaded_filename(tga_sound* s) {
	return (s && !s->olu()) ? s->path : std::string();
}

/* ---- sound environment: stubs ---- */
static bool tga_env_add_wall(float, float, float, float, float, float,
	const std::string&, int) {
	tga_stub_hit("sound_environment_add_wall");
	return false;
}
static bool tga_env_add_platform(float, float, float, float, float, float,
	const std::string&, int) {
	tga_stub_hit("sound_environment_add_platform");
	return false;
}
static bool tga_env_remove_wall(int) {
	tga_stub_hit("sound_environment_remove_wall");
	return false;
}
static bool tga_env_add_material(const std::string&, float, float, float, float,
	float, float, float, float) {
	tga_stub_hit("sound_environment_add_material");
	return false;
}
static void tga_env_reset() { tga_stub_hit("sound_environment_reset"); }
static void tga_env_commit() { tga_stub_hit("sound_environment_commit"); }
static bool tga_env_active() { return false; }
static int tga_env_check_wall(float, float, float, float, float, float) {
	tga_stub_hit("sound_environment_check_wall");
	return 0;
}
static void tga_env_strength_model(float, float) {
	tga_stub_hit("sound_environment_set_strength_model");
}
/* These return TEXT the game prints in a diagnostic key. Saying so plainly is
 * better than an empty string, which would read as "no walls" rather than
 * "walls are not implemented". */
static std::string tga_env_occlusion_info(float, float, float, float, float, float) {
	tga_stub_hit("sound_environment_occlusion_info");
	return "tg_audio: okluzyon henuz yok";
}
static std::string tga_env_sounds_debug() {
	tga_stub_hit("sound_environment_sounds_debug");
	return "tg_audio: ses ortami henuz yok";
}
static std::string tga_env_debug() {
	tga_stub_hit("sound_environment_debug");
	return "tg_audio: ses ortami henuz yok";
}

/* ---- the old engine's diagnostic counters ----
 *
 * Deliberately NOT counted as stubs; see the note at the top. Settable ones
 * keep their value so a tool that writes and reads back does not see its own
 * write vanish. */

static bool g_tgu_hrtf_valve = false;
static bool g_tgu_occlusion_resonant = false;

static bool g_tgu_phonon_propagation = false;
static float g_tgu_near_radius = 0.0f;
static float g_tgu_raw_peak = 0.0f;
static float g_tgu_in_peak = 0.0f;
static float g_tgu_out_peak = 0.0f;
static float g_tgu_peak_seen = 0.0f;

/* WIRED THROUGH, not stored and ignored. This flag chooses between two
 * distance models that differ by 12 dB at 25 units, so a stub here would mean
 * a script could ask for one model and get the other. */
static bool tgu_get_realistic_distance() { return tga_get_realistic_distance(); }
static void tgu_set_realistic_distance(bool v) { tga_set_realistic_distance(v); }
static bool tgu_get_hrtf_valve() { return g_tgu_hrtf_valve; }
static void tgu_set_hrtf_valve(bool v) { g_tgu_hrtf_valve = v; }
static bool tgu_get_occlusion_resonant() { return g_tgu_occlusion_resonant; }
static void tgu_set_occlusion_resonant(bool v) { g_tgu_occlusion_resonant = v; }
/* WIRED THROUGH, not stored and ignored: it chooses between legacy's stepped
 * distance and a continuous one, which is audible. */
static bool tgu_get_distance_quantize() { return tga_get_distance_quantize(); }
static void tgu_set_distance_quantize(bool v) { tga_set_distance_quantize(v); }
static bool tgu_get_phonon_propagation() { return g_tgu_phonon_propagation; }
static void tgu_set_phonon_propagation(bool v) { g_tgu_phonon_propagation = v; }
static float tgu_get_near_radius() { return g_tgu_near_radius; }
static void tgu_set_near_radius(float v) { g_tgu_near_radius = v; }
static float tgu_get_raw_peak() { return g_tgu_raw_peak; }
static void tgu_set_raw_peak(float v) { g_tgu_raw_peak = v; }
static float tgu_get_in_peak() { return g_tgu_in_peak; }
static void tgu_set_in_peak(float v) { g_tgu_in_peak = v; }
static float tgu_get_out_peak() { return g_tgu_out_peak; }
static void tgu_set_out_peak(float v) { g_tgu_out_peak = v; }
static float tgu_get_peak_seen() { return g_tgu_peak_seen; }
static void tgu_set_peak_seen(float v) { g_tgu_peak_seen = v; }

static double tgu_zero_d() { return 0.0; }
static float tgu_zero_f() { return 0.0f; }
static std::string tgu_empty_s() { return std::string(); }
/* The one with a real answer: tg_audio knows how many channels are playing. */
static int tgu_playing_channels() { return tga_playing_channels(); }
static int tgu_frame_size() { return g_tga_block; }
