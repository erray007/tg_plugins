/* tg_audio - spatial audio engine for tg.
 *
 * Written from scratch. Nothing is carried over from king_audio_engine;
 * legacy_sound is read as a design reference for the Steam Audio call order
 * only. See docs/superpowers/specs/2026-10-05-tg-audio-yeni-motor-design.md
 */

#include <string>
#include "../../src/nvgt_plugin.h"
#include "tga_engine.h"
#include "tga_capture.h"
#include "tga_render.h"
#include "tga_space.h"
#include "tga_dsp.h"
#include "tga_sound.h"

static std::string tga_version() { return "tg_audio 0.1"; }


plugin_main(nvgt_plugin_shared* shared) {
	prepare_plugin(shared);
	tga_dsp_init_desc();
	asIScriptEngine* e = shared->script_engine;
	e->RegisterGlobalFunction("string tg_audio_version()", asFUNCTION(tga_version), asCALL_CDECL);
	e->RegisterGlobalFunction("bool tga_engine_init()", asFUNCTION(tga_engine_init), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_engine_shutdown()", asFUNCTION(tga_engine_shutdown), asCALL_CDECL);
	e->RegisterGlobalFunction("bool get_TGA_AVAILABLE() property", asFUNCTION(tga_available), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_sample_rate()", asFUNCTION(tga_sample_rate), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_block_size()", asFUNCTION(tga_block_size), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_playing_channels()", asFUNCTION(tga_playing_channels), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_real_channels()", asFUNCTION(tga_real_channels), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_cpu_dsp()", asFUNCTION(tga_cpu_dsp), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_cpu_update()", asFUNCTION(tga_cpu_update), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_cpu_stream()", asFUNCTION(tga_cpu_stream), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_set_max_channels(int)", asFUNCTION(tga_set_max_channels), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_get_max_channels()", asFUNCTION(tga_get_max_channels), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_set_software_channels(int)", asFUNCTION(tga_set_software_channels), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_get_software_channels()", asFUNCTION(tga_get_software_channels), asCALL_CDECL);
	e->RegisterGlobalFunction("bool tga_engine_init_offline(const string&in)", asFUNCTION(tga_engine_init_offline), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_render(int)", asFUNCTION(tga_render), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_update()", asFUNCTION(tga_update), asCALL_CDECL);
	e->RegisterGlobalFunction("bool tga_phonon_ready()", asFUNCTION(tga_phonon_ready), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_phonon_frame_size()", asFUNCTION(tga_phonon_frame_size), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_phonon_sample_rate()", asFUNCTION(tga_phonon_sample_rate), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_set_hrtf_rms(bool)", asFUNCTION(tga_set_hrtf_rms), asCALL_CDECL);
	e->RegisterGlobalFunction("bool tga_get_hrtf_rms()", asFUNCTION(tga_get_hrtf_rms), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_passthrough_count()", asFUNCTION(tga_passthrough_count), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_passthrough_reset()", asFUNCTION(tga_passthrough_reset), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_pt_durum()", asFUNCTION(tga_pt_durum), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_pt_binaural()", asFUNCTION(tga_pt_binaural), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_pt_hrtf()", asFUNCTION(tga_pt_hrtf), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_pt_tampon()", asFUNCTION(tga_pt_tampon), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_pt_kanal()", asFUNCTION(tga_pt_kanal), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_pt_uzunluk()", asFUNCTION(tga_pt_uzunluk), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_en_uzun_blok()", asFUNCTION(tga_en_uzun_blok), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_en_kisa_blok()", asFUNCTION(tga_en_kisa_blok), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_kismi_sayi()", asFUNCTION(tga_kismi_sayi), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_kismi_son()", asFUNCTION(tga_kismi_son), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_kismi_onceki()", asFUNCTION(tga_kismi_onceki), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_son_kare()", asFUNCTION(tga_son_kare), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_read_calls()", asFUNCTION(tga_read_calls), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_read_frames()", asFUNCTION(tga_read_frames), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_read_stats_reset()", asFUNCTION(tga_read_stats_reset), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_skipped()", asFUNCTION(tga_skipped), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_dsp_created()", asFUNCTION(tga_dsp_created), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_dsp_create_us_total()", asFUNCTION(tga_dsp_create_us_total), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_dsp_create_us_avg()", asFUNCTION(tga_dsp_create_us_avg), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_dsp_create_us_max()", asFUNCTION(tga_dsp_create_us_max), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_dsp_stats_reset()", asFUNCTION(tga_dsp_stats_reset), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_us_binaural()", asFUNCTION(tga_us_binaural), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_us_direct()", asFUNCTION(tga_us_direct), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_us_fmod()", asFUNCTION(tga_us_fmod), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_worst_wall_us()", asFUNCTION(tga_worst_wall_us), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_worst_cycles()", asFUNCTION(tga_worst_cycles), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_typ_cycles()", asFUNCTION(tga_typ_cycles), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_release_thread_id()", asFUNCTION(tga_release_thread_id), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_game_thread_id()", asFUNCTION(tga_game_thread_id), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_release_other_thread()", asFUNCTION(tga_release_other_thread), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_dsp_released()", asFUNCTION(tga_dsp_released), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_live_at_shutdown()", asFUNCTION(tga_live_at_shutdown), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_live_now()", asFUNCTION(tga_live_now), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_pending_size()", asFUNCTION(tga_pending_size), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_drain_us_max()", asFUNCTION(tga_drain_us_max), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_drain_max_count()", asFUNCTION(tga_drain_max_count), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_drain_us_avg()", asFUNCTION(tga_drain_us_avg), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_drain_stats_reset()", asFUNCTION(tga_drain_stats_reset), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_drain_enable(bool)", asFUNCTION(tga_drain_enable), asCALL_CDECL);
	e->RegisterGlobalFunction("bool tga_capture_start(const string &in, double)", asFUNCTION(tga_capture_start), asCALL_CDECL);
	e->RegisterGlobalFunction("bool tga_capture_stop()", asFUNCTION(tga_capture_stop), asCALL_CDECL);
	e->RegisterGlobalFunction("bool tga_capture_running()", asFUNCTION(tga_capture_running), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_capture_frames()", asFUNCTION(tga_capture_frames), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_capture_written()", asFUNCTION(tga_capture_written), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_capture_dropped()", asFUNCTION(tga_capture_dropped), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_capture_peak()", asFUNCTION(tga_capture_peak), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_capture_clipped()", asFUNCTION(tga_capture_clipped), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_set_stop_mod(int)", asFUNCTION(tga_set_stop_mod), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_get_stop_mod()", asFUNCTION(tga_get_stop_mod), asCALL_CDECL);
	e->RegisterGlobalFunction("bool tga_drain_enabled()", asFUNCTION(tga_drain_enabled), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_snd_rel_us_max()", asFUNCTION(tga_snd_rel_us_max), asCALL_CDECL);
	e->RegisterGlobalFunction("uint tga_dsp_rel_us_max()", asFUNCTION(tga_dsp_rel_us_max), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_snd_rel_us_avg()", asFUNCTION(tga_snd_rel_us_avg), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_dsp_rel_us_avg()", asFUNCTION(tga_dsp_rel_us_avg), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_set_rolloff(double)", asFUNCTION(tga_set_rolloff), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_get_rolloff()", asFUNCTION(tga_get_rolloff), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_distance_attenuation(double, double, double)", asFUNCTION(tga_distance_attenuation), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_set_max_distance(double)", asFUNCTION(tga_set_max_distance), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_get_max_distance()", asFUNCTION(tga_get_max_distance), asCALL_CDECL);
	/* The sound type.
	
	EVERY script that loads this plugin must open with
	#pragma namespace sound upcoming. That is not about reaching this type -
	it is about the plugin loading at all. NVGT registers a built-in sound in
	the global namespace, so without the pragma the RegisterObjectType below
	returns asALREADY_REGISTERED and NVGT reports "failed to load plugin"
	for the whole plugin. Measured: tests without the pragma produced no
	output at all until it was added. */
	e->RegisterObjectType("sound", 0, asOBJ_REF);
	e->RegisterObjectBehaviour("sound", asBEHAVE_FACTORY, "sound@ f()", asFUNCTION(tga_sound_factory), asCALL_CDECL);
	e->RegisterObjectBehaviour("sound", asBEHAVE_ADDREF, "void f()", asMETHOD(tga_sound, add_ref), asCALL_THISCALL);
	e->RegisterObjectBehaviour("sound", asBEHAVE_RELEASE, "void f()", asMETHOD(tga_sound, release), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool load(const string&in)", asMETHOD(tga_sound, load), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool close()", asMETHOD(tga_sound, close), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool play()", asMETHOD(tga_sound, play), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool stop()", asMETHOD(tga_sound, stop), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool pause()", asMETHOD(tga_sound, pause), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool resume()", asMETHOD(tga_sound, resume), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool get_paused() const property", asMETHOD(tga_sound, paused), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool get_active() const property", asMETHOD(tga_sound, active), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "bool get_playing() const property", asMETHOD(tga_sound, playing), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "double get_length() const property", asMETHOD(tga_sound, length), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "double get_position() const property", asMETHOD(tga_sound, position), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "void set_volume(double) property", asMETHOD(tga_sound, set_volume), asCALL_THISCALL);
	e->RegisterObjectMethod("sound", "double get_volume() const property", asMETHOD(tga_sound, get_volume), asCALL_THISCALL);
	e->RegisterGlobalFunction("void tga_set_listener(double, double, double, double)", asFUNCTION(tga_set_listener), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_listener_x()", asFUNCTION(tga_listener_x), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_listener_y()", asFUNCTION(tga_listener_y), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_listener_z()", asFUNCTION(tga_listener_z), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_listener_rotation()", asFUNCTION(tga_listener_rotation), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_dir_x(double, double, double)", asFUNCTION(tga_dir_x), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_dir_y(double, double, double)", asFUNCTION(tga_dir_y), asCALL_CDECL);
	e->RegisterGlobalFunction("double tga_dir_z(double, double, double)", asFUNCTION(tga_dir_z), asCALL_CDECL);
	e->RegisterObjectMethod("sound", "void set_position(double, double, double)", asMETHOD(tga_sound, set_position), asCALL_THISCALL);
	return true;
}
