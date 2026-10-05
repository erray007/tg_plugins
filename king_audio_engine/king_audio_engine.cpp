/* king_audio_engine.cpp - FMOD-based audio engine plugin for NVGT
 * Replaces MiniAudio with FMOD Core API for higher quality audio playback and 3D positioning.
 * Uses Steam Audio (Phonon) for HRTF-based binaural spatialization.
 *
 * Usage in NVGT scripts:
 *   #pragma namespace sound upcoming
 *   #pragma plugin king_audio_engine
 *
 * Coordinate system note:
 *   NVGT uses: X = left/right, Y = depth/forward, Z = height/up
 *   FMOD uses: X = left/right, Y = height/up, Z = depth/forward
 *   We swap Y and Z when passing coordinates to FMOD.
 */

#include "king_common.h"
#include "king_phonon_scene.h"
#include "king_hrtf.h"
#include "king_slide.h"
#include "king_fx.h"
#include "king_environment.h"
#include "king_sanitize.h"
#include "king_init.h"
#include "king_capture.h"
#include "king_mixer.h"
#include "king_sound.h"
#include "king_microphone.h"
#include "king_opus.h"

// ============================================================================
// Master bus capture (see king_capture.h)
// ============================================================================

static bool script_capture_start(const std::string& filename, float seconds) { return king_capture_start(filename, seconds); }
static bool script_capture_stop() { return king_capture_stop(); }
/* Tampon doldu mu? Doldugunda kayit kendini durdurur ama DOSYA YAZILMAZ
(ses ipliginde dosya islemi yapilamaz). Script bunu gorup stop() cagirmali;
yoksa kullanici dolmayi fark etmez ve bir sonraki Shift+F1 tamponu sifirlar. */
static bool script_capture_is_full() { return g_capture_full.load(std::memory_order_relaxed); }
static bool script_capture_is_recording() { return king_capture_is_recording(); }
static float script_capture_elapsed() { return king_capture_elapsed(); }

// ============================================================================
// Global HRTF functions
// ============================================================================

static bool get_global_hrtf() { return g_global_hrtf; }
static void set_global_hrtf(bool enable) {
	g_global_hrtf = enable;
	if (enable && !g_phonon_context) init_phonon();
}

// ============================================================================
// Global listener state
// ============================================================================

static float g_listener_x = 0, g_listener_y = 0, g_listener_z = 0;
static float g_listener_rotation = 0;

static bool g_listener_dirty = false;

static void set_listener(float x, float y, float z, float rotation) {
	// Skip if listener hasn't moved
	if (x == g_listener_x && y == g_listener_y && z == g_listener_z && rotation == g_listener_rotation && !g_listener_dirty)
		return;
	g_listener_x = x; g_listener_y = y; g_listener_z = z;
	g_listener_rotation = rotation;
	g_listener_dirty = true;
	if (!g_system) return;
	FMOD_VECTOR pos = nvgt_to_fmod(x, y, z);
	FMOD_VECTOR vel = {0, 0, 0};
	float rad = deg2rad(rotation);
	FMOD_VECTOR fwd = nvgt_to_fmod(sinf(rad), cosf(rad), 0);
	FMOD_VECTOR up = {0, 1, 0};
	FMOD_System_Set3DListenerAttributes(g_system, 0, &pos, &vel, &fwd, &up);
	// Update environment listener
	env_update_listener(x, y, z, rotation);
}

// Ramps the master bus down to silence and waits for it to be heard.
//
// This is what to call before the game exits. It deliberately does NOT close
// FMOD.
//
// Closing it was tried and is worse than not shutting down at all: every sound
// object still alive in the script keeps an FMOD handle into a system that no
// longer exists, and the first destructor to run afterwards takes the process
// with it - measured at exit code 127 on every run, against a clean 0 when the
// system is simply left alone. The process is about to end anyway and the OS
// reclaims the device either way; the only thing actually missing at exit is the
// ramp, and that is what this does.
//
// Nothing calls it automatically. atexit deadlocks on the Windows loader lock,
// and the script engine's teardown callback (registered in plugin_main) is never
// reached by nvgt - both measured. legacy_sound has the same gap: its
// shutdown_sound() frees BASS and nothing anywhere calls it.
//
// Safe to call twice, safe to call with sounds still playing, and safe never to
// call - without it the last thing heard is the audio being cut mid-sample.
static void script_sound_master_fade_out(float fade_ms) {
	king_master_fade_out(fade_ms);
}

// How hard FMOD is working, as a percentage of one core. Diagnostic: a crackle
// that only shows up in the real game cannot be chased without knowing whether
// the mixer or the streamer is the one running out of time.
//
// `stream` is the one to watch now that every sound is a stream - it is the
// thread that refills the file buffers, and if it saturates, streams starve and
// the output breaks up.
static float king_cpu(int which) {
	if (!g_system) return 0.0f;
	FMOD_CPU_USAGE u;
	memset(&u, 0, sizeof(u));
	if (FMOD_System_GetCPUUsage(g_system, &u) != FMOD_OK) return 0.0f;
	switch (which) {
		case 0: return u.dsp;
		case 1: return u.stream;
		case 2: return u.update;
		default: return u.dsp + u.stream + u.geometry + u.update;
	}
}
static float get_cpu_dsp() { return king_cpu(0); }
static float get_cpu_stream() { return king_cpu(1); }
static float get_cpu_update() { return king_cpu(2); }
static float get_cpu_total() { return king_cpu(3); }

// How far ahead FMOD reads each stream.
//
// LEAVE IT ALONE unless you have measured the alternative. FMOD's own default is
// expressed in bytes, and overriding it with a time is not the harmless tuning
// knob it looks like: measured with 40 concurrent streams, three runs each,
// FMOD's own streamer CPU came out at
//
//     default (untouched)   13.2 %
//     100 ms                27.8 %
//     400 ms                77.7 %   <- nearly a whole core
//     1000 ms               19.6 %
//
// So the setting exists to be measured with, not to be raised on instinct. It
// also only applies to streams opened AFTER it is set - FMOD does not resize
// streams that are already open, which is easy to fool yourself with.
static unsigned int g_stream_buffer_ms = 0; // 0 = never set, FMOD's own default
static unsigned int get_stream_buffer_ms() {
	if (g_stream_buffer_ms) return g_stream_buffer_ms;
	if (!g_system) return 0;
	unsigned int sz = 0; FMOD_TIMEUNIT unit = 0;
	if (FMOD_System_GetStreamBufferSize(g_system, &sz, &unit) != FMOD_OK) return 0;
	return (unit == FMOD_TIMEUNIT_MS) ? sz : 0;
}
static void set_stream_buffer_ms(unsigned int ms) {
	if (!g_system || ms == 0) return;
	if (ms > 10000) ms = 10000;
	if (FMOD_System_SetStreamBufferSize(g_system, ms, FMOD_TIMEUNIT_MS) == FMOD_OK)
		g_stream_buffer_ms = ms;
}

// Call once per frame after all sound pools have been updated
static void king_system_update() {
	if (!g_system) return;
	FMOD_System_Update(g_system);
	// Free anything whose fade-out has finished; see king_pending_release.
	king_flush_pending_releases(false);
	/* DEVRETME YOLU: geometri degistiyse sahneyi isle, sonra kare basina BIR
	kez yayilimi cozdur. Burasi dogru yer cunku oyun bu fonksiyonu her kare
	cagiriyor (sound_pool.update_listener_3d sonunda) ve dinleyici konumu
	artik tazedir. */
	if (g_phonon_propagation) {
		ipl_scene_commit();
		ipl_run_direct(g_listener_x, g_listener_y, g_listener_z, g_listener_rotation * 0.01745329251f);
	}
	g_listener_dirty = false;
}

static float get_listener_x() { return g_listener_x; }
static float get_listener_y() { return g_listener_y; }
static float get_listener_z() { return g_listener_z; }
static float get_listener_rotation() { return g_listener_rotation; }

// ============================================================================
// Realistic distance attenuation
// ============================================================================

static bool get_realistic_distance() { return g_realistic_distance; }
static void set_realistic_distance(bool enable) { g_realistic_distance = enable; }
/* Yayilimi Steam Audio'ya devretme anahtari. Varsayilan KAPALI: elle yazilan
yol aynen duruyor ve iki yol kulakla/olcumle karsilastirilabiliyor. */
/* NaN/Inf sayaclari, SALT OKUNUR (king_sanitize.h). NaN'in gercekten olup
 olmadigini TAHMIN etmek yerine olcmek icin: sifirdan buyukse mikse gecersiz
 ornek girdi ve temizlendi. last_block kacinci miks blogunda oldugunu soyler,
 yani olayi kayitta bulmaya yarar. */
static double get_clamped_count() { return (double)g_clamped_count.load(std::memory_order_relaxed); }
static double get_clamped_last() { return (double)g_clamped_last_block.load(std::memory_order_relaxed); }
static double get_over_count() { return (double)g_over_count.load(std::memory_order_relaxed); }
/*
CALAN KANAL SAYISI -- "toplam mi, tek kaynak mi" celiskisini cozer.

Olculen celiski: master girisinde (DSP_TAIL) tepe 23.034 iken en gurultulu tek
HRTF cikisi 0.15, ve o anda msound=47. 47 kaynagin TAM FAZDA toplami 7 eder,
23 etmez. Yani master'a sayilandan cok daha fazla sey giriyor olmali: oyunda
on bir havuz var (p, sourcepool, musicpool, play_pool, distpool, itempool,
mpool, custompool, vp, ambpool, firepool) ve msound sayisi yalnizca birini
sayiyor. FMOD'un kendi sayaci hepsini birden soyler.
*/
static bool get_hrtf_valve() { return g_hrtf_valve; }
static void set_hrtf_valve(bool v) { g_hrtf_valve = v; }
static double get_uyanma_count() { return (double)g_hrtf_uyanma.load(std::memory_order_relaxed); }
static double get_iraksama_count() { return (double)g_hrtf_iraksama.load(std::memory_order_relaxed); }
static float get_iraksama_peak() { return g_hrtf_iraksama_tepe.load(std::memory_order_relaxed); }
static std::string get_iraksama_name() {
	int i = g_hrtf_iraksama_id.load(std::memory_order_relaxed);
	if (i < 0 || i >= KING_AD_SAYISI) return std::string("-");
	return std::string(g_sound_names[i]);
}
static bool script_anlik_yaz(const std::string& yol) { return king_anlik_yaz(yol); }
static bool script_anlik_hazir() { return g_anlik_hazir.load(std::memory_order_relaxed); }
static int get_playing_channels() {
	if (!g_system) return 0;
	int n = 0;
	FMOD_System_GetChannelsPlaying(g_system, &n, nullptr);
	return n;
}
static std::string get_peak_sound_name() {
	int i = g_peak_sound_id.load(std::memory_order_relaxed);
	if (i < 0 || i >= KING_AD_SAYISI) return std::string("-");
	return std::string(g_sound_names[i]);
}
static float get_hrtf_raw_peak() { return g_hrtf_raw_peak.load(std::memory_order_relaxed); }
static void set_hrtf_raw_peak(float v) { g_hrtf_raw_peak.store(v, std::memory_order_relaxed); }
static float get_hrtf_in_peak() { return g_hrtf_in_peak.load(std::memory_order_relaxed); }
static void set_hrtf_in_peak(float v) { g_hrtf_in_peak.store(v, std::memory_order_relaxed); }
static float get_hrtf_out_peak() { return g_hrtf_out_peak.load(std::memory_order_relaxed); }
static void set_hrtf_out_peak(float v) { g_hrtf_out_peak.store(v, std::memory_order_relaxed); }
static float get_peak_seen() { return g_peak_seen.load(std::memory_order_relaxed); }
static void set_peak_seen(float v) { g_peak_seen.store(v, std::memory_order_relaxed); }
static float get_sanitize_ceiling() { return g_sanitize_ceiling; }
static void set_sanitize_ceiling(float v) { g_sanitize_ceiling = (v < 1.0f) ? 1.0f : v; }
static double get_nonfinite_count() { return (double)g_nonfinite_count.load(std::memory_order_relaxed); }
static double get_nonfinite_last() { return (double)g_nonfinite_last_block.load(std::memory_order_relaxed); }
static bool get_occlusion_resonant() { return g_occlusion_resonant; }
static void set_occlusion_resonant(bool v) { g_occlusion_resonant = v; }
static bool get_distance_quantize() { return g_distance_quantize; }
static void set_distance_quantize(bool v) { g_distance_quantize = v; }
static bool get_phonon_propagation() { return g_phonon_propagation; }
static void set_phonon_propagation(bool v) { g_phonon_propagation = v; }
static float get_hrtf_blend_distance() { return g_hrtf_blend_distance; }
static void set_hrtf_blend_distance(float d) { g_hrtf_blend_distance = (d < 0.0f) ? 0.0f : d; }
/* HRTF blok teshis sayaclari, SALT OKUNUR (king_common.h nota bak). Kalan
sureksizlikler blok icinde tam 132. ornekte oturuyordu; bu ucu frame_size ile
gercek geri cagri uzunlugunun ayni OLMADIGINI tahminle degil olcumle soyler. */
static int get_hrtf_frame_size() { return (int)g_hrtf_dbg_frame.load(std::memory_order_relaxed); }
static int get_hrtf_block_min() { return (int)g_hrtf_dbg_len_min.load(std::memory_order_relaxed); }
static int get_hrtf_block_max() { return (int)g_hrtf_dbg_len_max.load(std::memory_order_relaxed); }
static float get_hrtf_direction_ease() { return g_hrtf_direction_ease; }
/* 0 = yumusatma YOK (legacy davranisi), 1 = aninda hedefe. Araligin disi kirpilir. */
static void set_hrtf_direction_ease(float d) { g_hrtf_direction_ease = (d < 0.0f) ? 0.0f : ((d > 1.0f) ? 1.0f : d); }

static float get_hrtf_near_radius() { return g_hrtf_near_radius; }
static void set_hrtf_near_radius(float d) { g_hrtf_near_radius = (d < 0.0f) ? 0.0f : d; }

// ============================================================================
// Master EQ control
// ============================================================================

static void set_master_eq(float low, float mid, float high) {
	if (!g_master_eq) return;
	FMOD_DSP_SetParameterFloat(g_master_eq, FMOD_DSP_THREE_EQ_LOWGAIN, low);
	FMOD_DSP_SetParameterFloat(g_master_eq, FMOD_DSP_THREE_EQ_MIDGAIN, mid);
	FMOD_DSP_SetParameterFloat(g_master_eq, FMOD_DSP_THREE_EQ_HIGHGAIN, high);
}

static float get_master_eq_low() {
	float v = 0; if (g_master_eq) FMOD_DSP_GetParameterFloat(g_master_eq, FMOD_DSP_THREE_EQ_LOWGAIN, &v, nullptr, 0); return v;
}
static void set_master_eq_low(float v) {
	if (g_master_eq) FMOD_DSP_SetParameterFloat(g_master_eq, FMOD_DSP_THREE_EQ_LOWGAIN, v);
}
static float get_master_eq_mid() {
	float v = 0; if (g_master_eq) FMOD_DSP_GetParameterFloat(g_master_eq, FMOD_DSP_THREE_EQ_MIDGAIN, &v, nullptr, 0); return v;
}
static void set_master_eq_mid(float v) {
	if (g_master_eq) FMOD_DSP_SetParameterFloat(g_master_eq, FMOD_DSP_THREE_EQ_MIDGAIN, v);
}
static float get_master_eq_high() {
	float v = 0; if (g_master_eq) FMOD_DSP_GetParameterFloat(g_master_eq, FMOD_DSP_THREE_EQ_HIGHGAIN, &v, nullptr, 0); return v;
}
static void set_master_eq_high(float v) {
	if (g_master_eq) FMOD_DSP_SetParameterFloat(g_master_eq, FMOD_DSP_THREE_EQ_HIGHGAIN, v);
}

// ============================================================================
// AngelScript Registration
// ============================================================================

static void RegisterScriptSound(asIScriptEngine* engine) {
	// --- Pack types ---
	engine->RegisterObjectType("king_pack", 0, asOBJ_REF);
	engine->RegisterObjectBehaviour("king_pack", asBEHAVE_ADDREF, "void f()", asMETHOD(pack_interface, duplicate), asCALL_THISCALL);
	engine->RegisterObjectBehaviour("king_pack", asBEHAVE_RELEASE, "void f()", asMETHOD(pack_interface, release), asCALL_THISCALL);
	engine->RegisterObjectBehaviour("king_pack", asBEHAVE_FACTORY, "king_pack@ f()", asFUNCTION(king_pack::factory), asCALL_CDECL);
	engine->RegisterObjectMethod("king_pack", "bool open(const string &in, const string &in)", asMETHOD(king_pack, open), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_pack", "void close()", asMETHOD(king_pack, close), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_pack", "bool add_file(const string &in, const string &in)", asMETHOD(king_pack, add_file), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_pack", "bool add_from_memory(const string &in, const string &in)", asMETHOD(king_pack, add_from_memory), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_pack", "uint64 get_file_count()", asMETHOD(king_pack, get_file_count), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_pack", "string get_file_name_at(uint64)", asMETHOD(king_pack, get_file_name_at), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_pack", "string get_file_content(const string &in)", asMETHOD(king_pack, get_file_content), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_pack", "bool remove_file(const string &in)", asMETHOD(king_pack, remove_file), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_pack", "void begin_batch()", asMETHOD(king_pack, begin_batch), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_pack", "bool end_batch()", asMETHOD(king_pack, end_batch), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_pack", "bool is_batching()", asMETHOD(king_pack, is_batching), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_pack", "uint64 get_wasted_bytes()", asMETHOD(king_pack, get_wasted_bytes), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_pack", "bool compact()", asMETHOD(king_pack, compact), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_pack", "bool compact_begin()", asMETHOD(king_pack, compact_begin), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_pack", "bool compact_step(uint)", asMETHOD(king_pack, compact_step), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_pack", "uint compact_progress()", asMETHOD(king_pack, compact_progress), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_pack", "bool compact_failed()", asMETHOD(king_pack, compact_failed), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_pack", "bool compact_finish()", asMETHOD(king_pack, compact_finish), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_pack", "void compact_abort()", asMETHOD(king_pack, compact_abort), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_pack", "bool file_exists(const string &in)", asMETHOD(king_pack, file_exists), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_pack", "uint64 get_file_size(const string &in)", asMETHOD(king_pack, get_file_size), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_pack", "bool extract_file(const string &in, const string &in)", asMETHOD(king_pack, extract_file), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_pack", "string[]@ get_file_list()", asMETHOD(king_pack, get_file_list), asCALL_THISCALL);

	engine->RegisterObjectType("king_virtual_pack", 0, asOBJ_REF);
	engine->RegisterObjectBehaviour("king_virtual_pack", asBEHAVE_ADDREF, "void f()", asMETHOD(pack_interface, duplicate), asCALL_THISCALL);
	engine->RegisterObjectBehaviour("king_virtual_pack", asBEHAVE_RELEASE, "void f()", asMETHOD(pack_interface, release), asCALL_THISCALL);
	engine->RegisterObjectBehaviour("king_virtual_pack", asBEHAVE_FACTORY, "king_virtual_pack@ f()", asFUNCTION(king_virtual_pack::factory), asCALL_CDECL);
	engine->RegisterObjectMethod("king_virtual_pack", "bool open(const string &in, const string &in)", asMETHOD(king_virtual_pack, open), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_virtual_pack", "void close()", asMETHOD(king_virtual_pack, close), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_virtual_pack", "bool add_file(const string &in, const string &in)", asMETHOD(king_virtual_pack, add_file), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_virtual_pack", "bool add_from_memory(const string &in, const string &in)", asMETHOD(king_virtual_pack, add_from_memory), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_virtual_pack", "uint64 get_file_count()", asMETHOD(king_virtual_pack, get_file_count), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_virtual_pack", "string get_file_name_at(uint64)", asMETHOD(king_virtual_pack, get_file_name_at), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_virtual_pack", "string get_file_content(const string &in)", asMETHOD(king_virtual_pack, get_file_content), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_virtual_pack", "bool file_exists(const string &in)", asMETHOD(king_virtual_pack, file_exists), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_virtual_pack", "uint64 get_file_size(const string &in)", asMETHOD(king_virtual_pack, get_file_size), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_virtual_pack", "bool extract_file(const string &in, const string &in)", asMETHOD(king_virtual_pack, extract_file), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_virtual_pack", "string[]@ get_file_list()", asMETHOD(king_virtual_pack, get_file_list), asCALL_THISCALL);

	// --- Mixer ---
	engine->RegisterObjectType("mixer", 0, asOBJ_REF);
	engine->RegisterObjectBehaviour("mixer", asBEHAVE_FACTORY, "mixer @m()", asFUNCTION(ScriptMixer_Factory), asCALL_CDECL);
	engine->RegisterObjectBehaviour("mixer", asBEHAVE_ADDREF, "void f()", asMETHOD(king_mixer, AddRef), asCALL_THISCALL);
	engine->RegisterObjectBehaviour("mixer", asBEHAVE_RELEASE, "void f()", asMETHOD(king_mixer, Release), asCALL_THISCALL);

	// --- Sound ---
	engine->RegisterObjectType("sound", 0, asOBJ_REF);
	engine->RegisterObjectBehaviour("sound", asBEHAVE_FACTORY, "sound @s()", asFUNCTION(ScriptSound_Factory), asCALL_CDECL);
	engine->RegisterObjectBehaviour("sound", asBEHAVE_ADDREF, "void f()", asMETHOD(king_sound, AddRef), asCALL_THISCALL);
	engine->RegisterObjectBehaviour("sound", asBEHAVE_RELEASE, "void f()", asMETHOD(king_sound, Release), asCALL_THISCALL);
	engine->RegisterObjectProperty("sound", "const string loaded_filename", asOFFSET(king_sound, loaded_filename));

	engine->RegisterObjectMethod("sound", "bool close()", asMETHOD(king_sound, close), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool load(const string &in filename, king_pack@ pack_file = null)", asMETHOD(king_sound, load), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool load(const string &in filename, king_virtual_pack@ pack_file)", asMETHOD(king_sound, load_vp), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool load_url(const string &in url)", asMETHOD(king_sound, load_url), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool stream(const string &in filename, king_pack@ pack_file = null)", asMETHOD(king_sound, stream), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool stream(const string &in filename, king_virtual_pack@ pack_file)", asMETHOD(king_sound, stream_vp), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool load_samples(array<int16>@ samples, int sample_rate = 44100, int channels = 1)", asMETHOD(king_sound, load_samples), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool load_pcm(const string &in data, int sample_rate = 44100, int channels = 1)", asMETHOD(king_sound, load_pcm), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool push_memory(const string &in data, bool end_stream = false, int pcm_rate = 0, int pcm_channels = 0)", asMETHOD(king_sound, push_string), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool set_position(float listener_x, float listener_y, float listener_z, float sound_x, float sound_y, float sound_z, float rotation = 0.0, float pan_step = 1.0, float volume_step = 1.0)", asMETHOD(king_sound, set_position), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool set_mixer(mixer@ mixer = null)", asMETHOD(king_sound, set_mixer), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "void set_hrtf(bool enable = true)", asMETHOD(king_sound, set_hrtf), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "void set_length(float length = 0.0)", asMETHOD(king_sound, set_length), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "int set_fx(const string &in fx, int index = -1)", asMETHOD(king_sound, set_fx), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool play(bool reset_loop_state = true)", asMETHOD(king_sound, play), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool play_wait()", asMETHOD(king_sound, play_wait), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool play_looped()", asMETHOD(king_sound, play_looped), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool pause()", asMETHOD(king_sound, pause), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool stop()", asMETHOD(king_sound, stop), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool seek(float position)", asMETHOD(king_sound, seek), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool get_active() const property", asMETHOD(king_sound, is_active), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool get_playing() const property", asMETHOD(king_sound, is_playing), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool get_paused() const property", asMETHOD(king_sound, is_paused), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool get_sliding() const property", asMETHOD(king_sound, is_sliding), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool get_pan_sliding() const property", asMETHOD(king_sound, is_pan_sliding), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool get_pitch_sliding() const property", asMETHOD(king_sound, is_pitch_sliding), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool get_volume_sliding() const property", asMETHOD(king_sound, is_volume_sliding), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "float get_length() const property", asMETHOD(king_sound, get_length_ms), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "float get_position() const property", asMETHOD(king_sound, get_position_ms), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "float get_pitch() const property", asMETHOD(king_sound, get_pitch), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "void set_pitch(float) property", asMETHOD(king_sound, set_pitch), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool slide_pitch(float, uint)", asMETHOD(king_sound, slide_pitch), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "float get_pan() const property", asMETHOD(king_sound, get_pan), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "void set_pan(float) property", asMETHOD(king_sound, set_pan), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool slide_pan(float, uint)", asMETHOD(king_sound, slide_pan), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "float get_volume() const property", asMETHOD(king_sound, get_volume), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "void set_volume(float) property", asMETHOD(king_sound, set_volume), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "bool slide_volume(float, uint)", asMETHOD(king_sound, slide_volume), asCALL_THISCALL);
	engine->RegisterObjectMethod("sound", "double get_pitch_lower_limit() const property", asMETHOD(king_sound, pitch_lower_limit), asCALL_THISCALL);

	// --- Mixer methods ---
	engine->RegisterObjectMethod("mixer", "bool set_mixer(mixer@ = null)", asMETHOD(king_mixer, set_mixer), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "bool add_mixer(mixer@)", asMETHOD(king_mixer, add_mixer), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "bool remove_mixer(mixer@)", asMETHOD(king_mixer, remove_mixer), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "bool add_sound(sound@)", asMETHOD(king_mixer, add_sound), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "bool remove_sound(sound@)", asMETHOD(king_mixer, remove_sound), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "bool set_reverb(float decay_time, float wet = 0.0, float dry = -80.0, float diffusion = 80.0, float density = 60.0, float early_delay = 5.0, float late_delay = 10.0, float hf_reference = 5000.0, float hf_decay_ratio = 50.0, float low_shelf_freq = 250.0, float low_shelf_gain = 0.0, float high_cut = 8000.0, float early_late_mix = 60.0)", asMETHOD(king_mixer, set_reverb), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "bool set_reverb_preset(const string &in preset, float wet = 0.0, float dry = -80.0)", asMETHOD(king_mixer, set_reverb_preset), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "void remove_reverb()", asMETHOD(king_mixer, remove_reverb), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "bool set_convolution(const string &in filename, float wet = 0.0, float dry = 0.0, bool linked = false)", asMETHOD(king_mixer, set_convolution), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "bool set_convolution(const string &in filename, king_pack@ pack, float wet = 0.0, float dry = 0.0, bool linked = false)", asMETHOD(king_mixer, set_convolution_pack), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "void set_hrtf(bool = true)", asMETHOD(king_mixer, set_hrtf), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "bool set_position(float, float, float, float, float, float, float)", asMETHOD(king_mixer, set_position), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "int set_fx(const string &in fx, int index = -1)", asMETHOD(king_mixer, set_fx), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "bool get_sliding() const property", asMETHOD(king_mixer, is_sliding), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "bool get_pan_sliding() const property", asMETHOD(king_mixer, is_pan_sliding), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "bool get_pitch_sliding() const property", asMETHOD(king_mixer, is_pitch_sliding), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "bool get_volume_sliding() const property", asMETHOD(king_mixer, is_volume_sliding), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "float get_pitch() const property", asMETHOD(king_mixer, get_pitch), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "void set_pitch(float) property", asMETHOD(king_mixer, set_pitch), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "bool slide_pitch(float, uint)", asMETHOD(king_mixer, slide_pitch), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "float get_pan() const property", asMETHOD(king_mixer, get_pan), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "void set_pan(float) property", asMETHOD(king_mixer, set_pan), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "bool slide_pan(float, uint)", asMETHOD(king_mixer, slide_pan), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "float get_volume() const property", asMETHOD(king_mixer, get_volume), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "void set_volume(float) property", asMETHOD(king_mixer, set_volume), asCALL_THISCALL);
	engine->RegisterObjectMethod("mixer", "bool slide_volume(float, uint)", asMETHOD(king_mixer, slide_volume), asCALL_THISCALL);

	// --- Global functions ---
	engine->RegisterGlobalFunction("bool get_SOUND_AVAILABLE() property", asFUNCTION(king_sound_available), asCALL_CDECL);
	engine->RegisterGlobalFunction("float get_sound_master_volume() property", asFUNCTION(get_master_volume), asCALL_CDECL);
	engine->RegisterGlobalFunction("void set_sound_master_volume(float) property", asFUNCTION(set_master_volume), asCALL_CDECL);
	engine->RegisterGlobalFunction("uint get_sound_output_device() property", asFUNCTION(get_output_device), asCALL_CDECL);
	engine->RegisterGlobalFunction("void set_sound_output_device(uint) property", asFUNCTION(set_output_device), asCALL_CDECL);
	engine->RegisterGlobalFunction("uint get_sound_output_device_count() property", asFUNCTION(get_output_device_count), asCALL_CDECL);
	engine->RegisterGlobalFunction("string[]@ get_sound_output_devices() property", asFUNCTION(get_output_devices), asCALL_CDECL);
	engine->RegisterGlobalFunction("uint get_sound_input_device() property", asFUNCTION(get_input_device), asCALL_CDECL);
	engine->RegisterGlobalFunction("void set_sound_input_device(uint) property", asFUNCTION(set_input_device), asCALL_CDECL);
	engine->RegisterGlobalFunction("uint get_sound_input_device_count() property", asFUNCTION(get_input_device_count), asCALL_CDECL);
	engine->RegisterGlobalFunction("string[]@ get_sound_input_devices() property", asFUNCTION(get_input_devices), asCALL_CDECL);

	// --- king_microphone ---
	engine->RegisterObjectType("king_microphone", 0, asOBJ_REF);
	engine->RegisterObjectBehaviour("king_microphone", asBEHAVE_ADDREF, "void f()", asMETHOD(king_microphone, duplicate), asCALL_THISCALL);
	engine->RegisterObjectBehaviour("king_microphone", asBEHAVE_RELEASE, "void f()", asMETHOD(king_microphone, release), asCALL_THISCALL);
	engine->RegisterObjectBehaviour("king_microphone", asBEHAVE_FACTORY, "king_microphone@ f()", asFUNCTIONPR(king_microphone::factory, (), king_microphone*), asCALL_CDECL);
	engine->RegisterObjectBehaviour("king_microphone", asBEHAVE_FACTORY, "king_microphone@ f(int)", asFUNCTIONPR(king_microphone::factory_device, (int), king_microphone*), asCALL_CDECL);
	engine->RegisterObjectMethod("king_microphone", "bool start()", asMETHOD(king_microphone, start), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_microphone", "bool stop()", asMETHOD(king_microphone, stop), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_microphone", "bool get_active() const property", asMETHOD(king_microphone, get_active), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_microphone", "bool play_back()", asMETHOD(king_microphone, play_back), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_microphone", "bool play_back(mixer@)", asMETHOD(king_microphone, play_back_to_mixer), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_microphone", "void stop_playback()", asMETHOD(king_microphone, stop_playback), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_microphone", "int get_device() const property", asMETHOD(king_microphone, get_device), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_microphone", "void set_device(int) property", asMETHOD(king_microphone, set_device), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_microphone", "float get_volume() const property", asMETHOD(king_microphone, get_volume), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_microphone", "void set_volume(float) property", asMETHOD(king_microphone, set_volume), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_microphone", "int get_sample_rate() const property", asMETHOD(king_microphone, get_sample_rate), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_microphone", "void set_sample_rate(int) property", asMETHOD(king_microphone, set_sample_rate), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_microphone", "int get_channels() const property", asMETHOD(king_microphone, get_channels), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_microphone", "void set_channels(int) property", asMETHOD(king_microphone, set_channels), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_microphone", "float get_buffer_length() const property", asMETHOD(king_microphone, get_buffer_length), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_microphone", "void set_buffer_length(float) property", asMETHOD(king_microphone, set_buffer_length), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_microphone", "float get_gain() const property", asMETHOD(king_microphone, get_gain), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_microphone", "void set_gain(float) property", asMETHOD(king_microphone, set_gain), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_microphone", "bool save(const string &in)", asMETHOD(king_microphone, save), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_microphone", "string get_data()", asMETHOD(king_microphone, get_data), asCALL_THISCALL);
	engine->RegisterObjectMethod("king_microphone", "bool is_recording() const", asMETHOD(king_microphone, is_recording), asCALL_THISCALL);

	engine->RegisterGlobalFunction("bool get_king_global_hrtf() property", asFUNCTION(get_global_hrtf), asCALL_CDECL);
	engine->RegisterGlobalFunction("void set_king_global_hrtf(bool) property", asFUNCTION(set_global_hrtf), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool get_king_realistic_distance() property", asFUNCTION(get_realistic_distance), asCALL_CDECL);
	engine->RegisterGlobalFunction("void set_king_realistic_distance(bool) property", asFUNCTION(set_realistic_distance), asCALL_CDECL);
	engine->RegisterGlobalFunction("double get_king_clamped_count() property", asFUNCTION(get_clamped_count), asCALL_CDECL);
	engine->RegisterGlobalFunction("double get_king_clamped_last() property", asFUNCTION(get_clamped_last), asCALL_CDECL);
	engine->RegisterGlobalFunction("double get_king_over_count() property", asFUNCTION(get_over_count), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool get_king_hrtf_valve() property", asFUNCTION(get_hrtf_valve), asCALL_CDECL);
	engine->RegisterGlobalFunction("void set_king_hrtf_valve(bool) property", asFUNCTION(set_hrtf_valve), asCALL_CDECL);
	engine->RegisterGlobalFunction("double get_king_uyanma_count() property", asFUNCTION(get_uyanma_count), asCALL_CDECL);
	engine->RegisterGlobalFunction("double get_king_iraksama_count() property", asFUNCTION(get_iraksama_count), asCALL_CDECL);
	engine->RegisterGlobalFunction("float get_king_iraksama_peak() property", asFUNCTION(get_iraksama_peak), asCALL_CDECL);
	engine->RegisterGlobalFunction("string get_king_iraksama_name() property", asFUNCTION(get_iraksama_name), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool king_anlik_hazir()", asFUNCTION(script_anlik_hazir), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool king_anlik_yaz(const string &in)", asFUNCTION(script_anlik_yaz), asCALL_CDECL);
	engine->RegisterGlobalFunction("int get_king_playing_channels() property", asFUNCTION(get_playing_channels), asCALL_CDECL);
	engine->RegisterGlobalFunction("string get_king_peak_sound_name() property", asFUNCTION(get_peak_sound_name), asCALL_CDECL);
	engine->RegisterGlobalFunction("float get_king_hrtf_raw_peak() property", asFUNCTION(get_hrtf_raw_peak), asCALL_CDECL);
	engine->RegisterGlobalFunction("void set_king_hrtf_raw_peak(float) property", asFUNCTION(set_hrtf_raw_peak), asCALL_CDECL);
	engine->RegisterGlobalFunction("float get_king_hrtf_in_peak() property", asFUNCTION(get_hrtf_in_peak), asCALL_CDECL);
	engine->RegisterGlobalFunction("void set_king_hrtf_in_peak(float) property", asFUNCTION(set_hrtf_in_peak), asCALL_CDECL);
	engine->RegisterGlobalFunction("float get_king_hrtf_out_peak() property", asFUNCTION(get_hrtf_out_peak), asCALL_CDECL);
	engine->RegisterGlobalFunction("void set_king_hrtf_out_peak(float) property", asFUNCTION(set_hrtf_out_peak), asCALL_CDECL);
	engine->RegisterGlobalFunction("float get_king_peak_seen() property", asFUNCTION(get_peak_seen), asCALL_CDECL);
	engine->RegisterGlobalFunction("void set_king_peak_seen(float) property", asFUNCTION(set_peak_seen), asCALL_CDECL);
	engine->RegisterGlobalFunction("float get_king_sanitize_ceiling() property", asFUNCTION(get_sanitize_ceiling), asCALL_CDECL);
	engine->RegisterGlobalFunction("void set_king_sanitize_ceiling(float) property", asFUNCTION(set_sanitize_ceiling), asCALL_CDECL);
	engine->RegisterGlobalFunction("double get_king_nonfinite_count() property", asFUNCTION(get_nonfinite_count), asCALL_CDECL);
	engine->RegisterGlobalFunction("double get_king_nonfinite_last() property", asFUNCTION(get_nonfinite_last), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool get_king_occlusion_resonant() property", asFUNCTION(get_occlusion_resonant), asCALL_CDECL);
	engine->RegisterGlobalFunction("void set_king_occlusion_resonant(bool) property", asFUNCTION(set_occlusion_resonant), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool get_king_distance_quantize() property", asFUNCTION(get_distance_quantize), asCALL_CDECL);
	engine->RegisterGlobalFunction("void set_king_distance_quantize(bool) property", asFUNCTION(set_distance_quantize), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool get_king_phonon_propagation() property", asFUNCTION(get_phonon_propagation), asCALL_CDECL);
	engine->RegisterGlobalFunction("void set_king_phonon_propagation(bool) property", asFUNCTION(set_phonon_propagation), asCALL_CDECL);
	engine->RegisterGlobalFunction("float get_king_hrtf_blend_distance() property", asFUNCTION(get_hrtf_blend_distance), asCALL_CDECL);
	engine->RegisterGlobalFunction("void set_king_hrtf_blend_distance(float) property", asFUNCTION(set_hrtf_blend_distance), asCALL_CDECL);
	engine->RegisterGlobalFunction("float get_king_hrtf_direction_ease() property", asFUNCTION(get_hrtf_direction_ease), asCALL_CDECL);
	engine->RegisterGlobalFunction("void set_king_hrtf_direction_ease(float) property", asFUNCTION(set_hrtf_direction_ease), asCALL_CDECL);
	engine->RegisterGlobalFunction("int get_king_hrtf_frame_size() property", asFUNCTION(get_hrtf_frame_size), asCALL_CDECL);
	engine->RegisterGlobalFunction("int get_king_hrtf_block_min() property", asFUNCTION(get_hrtf_block_min), asCALL_CDECL);
	engine->RegisterGlobalFunction("int get_king_hrtf_block_max() property", asFUNCTION(get_hrtf_block_max), asCALL_CDECL);
	engine->RegisterGlobalFunction("float get_king_hrtf_near_radius() property", asFUNCTION(get_hrtf_near_radius), asCALL_CDECL);
	engine->RegisterGlobalFunction("void set_king_hrtf_near_radius(float) property", asFUNCTION(set_hrtf_near_radius), asCALL_CDECL);
	engine->RegisterGlobalFunction("void set_default_pack(king_pack@)", asFUNCTION(set_default_pack_kp), asCALL_CDECL);
	engine->RegisterGlobalFunction("void set_default_pack(king_virtual_pack@)", asFUNCTION(set_default_pack_vp), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool king_encrypt_file(const string &in, const string &in, const string &in)", asFUNCTION(king_encrypt_file), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool king_decrypt_file(const string &in, const string &in, const string &in)", asFUNCTION(king_decrypt_file), asCALL_CDECL);
	engine->RegisterGlobalFunction("void set_listener(float, float, float, float)", asFUNCTION(set_listener), asCALL_CDECL);
	engine->RegisterGlobalFunction("void king_system_update()", asFUNCTION(king_system_update), asCALL_CDECL);
	engine->RegisterGlobalFunction("void sound_master_fade_out(float fade_ms = 30)", asFUNCTION(script_sound_master_fade_out), asCALL_CDECL);
	engine->RegisterGlobalFunction("float get_sound_cpu_dsp() property", asFUNCTION(get_cpu_dsp), asCALL_CDECL);
	engine->RegisterGlobalFunction("float get_sound_cpu_stream() property", asFUNCTION(get_cpu_stream), asCALL_CDECL);
	engine->RegisterGlobalFunction("float get_sound_cpu_update() property", asFUNCTION(get_cpu_update), asCALL_CDECL);
	engine->RegisterGlobalFunction("float get_sound_cpu_total() property", asFUNCTION(get_cpu_total), asCALL_CDECL);
	engine->RegisterGlobalFunction("uint get_sound_stream_buffer_ms() property", asFUNCTION(get_stream_buffer_ms), asCALL_CDECL);
	engine->RegisterGlobalFunction("void set_sound_stream_buffer_ms(uint) property", asFUNCTION(set_stream_buffer_ms), asCALL_CDECL);
	engine->RegisterGlobalFunction("float get_listener_x() property", asFUNCTION(get_listener_x), asCALL_CDECL);
	engine->RegisterGlobalFunction("float get_listener_y() property", asFUNCTION(get_listener_y), asCALL_CDECL);
	engine->RegisterGlobalFunction("float get_listener_z() property", asFUNCTION(get_listener_z), asCALL_CDECL);
	engine->RegisterGlobalFunction("float get_listener_rotation() property", asFUNCTION(get_listener_rotation), asCALL_CDECL);

	// --- Master EQ ---
	engine->RegisterGlobalFunction("void sound_master_eq(float low, float mid, float high)", asFUNCTION(set_master_eq), asCALL_CDECL);
	engine->RegisterGlobalFunction("float get_sound_master_eq_low() property", asFUNCTION(get_master_eq_low), asCALL_CDECL);
	engine->RegisterGlobalFunction("void set_sound_master_eq_low(float) property", asFUNCTION(set_master_eq_low), asCALL_CDECL);
	engine->RegisterGlobalFunction("float get_sound_master_eq_mid() property", asFUNCTION(get_master_eq_mid), asCALL_CDECL);
	engine->RegisterGlobalFunction("void set_sound_master_eq_mid(float) property", asFUNCTION(set_master_eq_mid), asCALL_CDECL);
	engine->RegisterGlobalFunction("float get_sound_master_eq_high() property", asFUNCTION(get_master_eq_high), asCALL_CDECL);
	engine->RegisterGlobalFunction("void set_sound_master_eq_high(float) property", asFUNCTION(set_master_eq_high), asCALL_CDECL);

	// --- Sound Environment (Phonon occlusion/reflection) ---
	engine->RegisterGlobalFunction("bool sound_environment_add_wall(float minx, float maxx, float miny, float maxy, float minz, float maxz, const string &in type = \"generic\", int id = -1)", asFUNCTION(script_env_add_wall), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool sound_environment_add_platform(float minx, float maxx, float miny, float maxy, float minz, float maxz, const string &in type = \"generic\", int id = -1)", asFUNCTION(script_env_add_platform), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool sound_environment_remove_wall(int id)", asFUNCTION(script_env_remove_wall), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool sound_environment_add_material(const string &in name, float abs_low, float abs_mid, float abs_high, float scattering, float trans_low, float trans_mid, float trans_high, float strength = 0)", asFUNCTION(script_env_add_material), asCALL_CDECL);
	engine->RegisterGlobalFunction("void sound_environment_reset()", asFUNCTION(script_env_reset), asCALL_CDECL);
	// Records the engine's own output to a wav while it keeps playing normally,
	// so a fault that has to be heard to be provoked can still be measured.
	engine->RegisterGlobalFunction("bool sound_capture_start(const string &in filename, float seconds = 60)", asFUNCTION(script_capture_start), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool sound_capture_stop()", asFUNCTION(script_capture_stop), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool sound_capture_full()", asFUNCTION(script_capture_is_full), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool sound_capture_recording()", asFUNCTION(script_capture_is_recording), asCALL_CDECL);
	engine->RegisterGlobalFunction("float sound_capture_elapsed()", asFUNCTION(script_capture_elapsed), asCALL_CDECL);
	engine->RegisterGlobalFunction("void sound_environment_commit()", asFUNCTION(script_env_commit), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool get_sound_environment_active() property", asFUNCTION(script_env_is_active), asCALL_CDECL);
	engine->RegisterGlobalFunction("int sound_environment_check_wall(float lx, float ly, float lz, float sx, float sy, float sz)", asFUNCTION(script_env_check_wall), asCALL_CDECL);
	engine->RegisterGlobalFunction("void sound_environment_set_strength_model(float base, float floor_hz = 1200)", asFUNCTION(script_env_set_strength_model), asCALL_CDECL);
	engine->RegisterGlobalFunction("string sound_environment_occlusion_info(float lx, float ly, float lz, float sx, float sy, float sz)", asFUNCTION(script_env_occlusion_info), asCALL_CDECL);
	engine->RegisterGlobalFunction("string sound_environment_sounds_debug()", asFUNCTION(script_env_sounds_debug), asCALL_CDECL);
	engine->RegisterGlobalFunction("string sound_environment_debug()", asFUNCTION(script_env_debug), asCALL_CDECL);

	// --- Opus codec (ID-based, thread-safe) ---
	engine->RegisterGlobalFunction("int opus_encoder_create(int sample_rate, int channels, int bitrate = 24000, int frame_ms = 20)", asFUNCTION(script_opus_encoder_create), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool opus_encoder_destroy(int id)", asFUNCTION(script_opus_encoder_destroy), asCALL_CDECL);
	engine->RegisterGlobalFunction("string opus_encode(int id, const string &in pcm_data)", asFUNCTION(script_opus_encode), asCALL_CDECL);
	engine->RegisterGlobalFunction("string opus_encode_float(int id, float[]@ pcm)", asFUNCTION(script_opus_encode_float), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool opus_encoder_set_bitrate(int id, int bitrate)", asFUNCTION(script_opus_encoder_set_bitrate), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool opus_encoder_set_complexity(int id, int complexity)", asFUNCTION(script_opus_encoder_set_complexity), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool opus_encoder_set_fec(int id, bool enable)", asFUNCTION(script_opus_encoder_set_fec), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool opus_encoder_set_dtx(int id, bool enable)", asFUNCTION(script_opus_encoder_set_dtx), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool opus_encoder_set_packet_loss(int id, int percentage)", asFUNCTION(script_opus_encoder_set_packet_loss), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool opus_encoder_set_signal(int id, int signal_type)", asFUNCTION(script_opus_encoder_set_signal), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool opus_encoder_reset(int id)", asFUNCTION(script_opus_encoder_reset), asCALL_CDECL);
	engine->RegisterGlobalFunction("int opus_decoder_create(int sample_rate, int channels, int frame_ms = 20)", asFUNCTION(script_opus_decoder_create), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool opus_decoder_destroy(int id)", asFUNCTION(script_opus_decoder_destroy), asCALL_CDECL);
	engine->RegisterGlobalFunction("string opus_decode(int id, const string &in encoded_data)", asFUNCTION(script_opus_decode), asCALL_CDECL);
	engine->RegisterGlobalFunction("int opus_decode_float(int id, const string &in encoded_data, float[]@ pcm)", asFUNCTION(script_opus_decode_float), asCALL_CDECL);
	engine->RegisterGlobalFunction("bool opus_decoder_reset(int id)", asFUNCTION(script_opus_decoder_reset), asCALL_CDECL);
}

// Registered against the script engine's teardown, which is where a plugin can
// safely close FMOD: unlike atexit (disabled below - it deadlocked on the
// Windows loader lock) the DLL is still loaded when the engine is destroyed.
//
// MEASURED: nvgt does not actually reach it. The callback registers fine, but
// running a script to completion never fires it - the engine is not destroyed
// on this path - so the shutdown ramp has to be asked for explicitly with
// sound_shutdown(). It is left registered because it costs nothing and is the
// right hook if that ever changes.
//
// Without either, the process dies with FMOD still running and whatever was
// sounding is cut off between one sample and the next: a loop part way through
// a cycle, a reverb tail still decaying. That cut is the last thing the player
// hears. legacy_sound has exactly the same gap - its shutdown_sound() frees
// BASS, and nothing anywhere calls it.
static const asPWORD KING_ENGINE_USERDATA = 0x4B494E47; // 'KING'

static void king_engine_cleanup(asIScriptEngine*) {
	if (!g_initialized) return;
	king_master_fade_out(30.0f);
	king_shutdown();
}

plugin_main(nvgt_plugin_shared* shared) {
	if (!prepare_plugin(shared)) return false;
	g_ScriptEngine = shared->script_engine;
	CScriptArray::SetMemoryFunctions(std::malloc, std::free);
	RegisterScriptSound(g_ScriptEngine);
	// std::atexit(king_atexit); // Loader Lock Deadlock on exit!
	// The cleanup callback only fires for a userdata slot that has been set, so
	// the value here is a marker and nothing reads it.
	g_ScriptEngine->SetUserData((void*)1, KING_ENGINE_USERDATA);
	g_ScriptEngine->SetEngineUserDataCleanupCallback(king_engine_cleanup, KING_ENGINE_USERDATA);
	return true;
}
