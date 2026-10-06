/* tg_audio - spatial audio engine for tg.
 *
 * Written from scratch. Nothing is carried over from king_audio_engine;
 * legacy_sound is read as a design reference for the Steam Audio call order
 * only. See docs/superpowers/specs/2026-10-05-tg-audio-yeni-motor-design.md
 */

#include <string>
#include "../../src/nvgt_plugin.h"
#include "tga_engine.h"
#include "tga_render.h"

static std::string tga_version() { return "tg_audio 0.1"; }

plugin_main(nvgt_plugin_shared* shared) {
	prepare_plugin(shared);
	asIScriptEngine* e = shared->script_engine;
	e->RegisterGlobalFunction("string tg_audio_version()", asFUNCTION(tga_version), asCALL_CDECL);
	e->RegisterGlobalFunction("bool tga_engine_init()", asFUNCTION(tga_engine_init), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_engine_shutdown()", asFUNCTION(tga_engine_shutdown), asCALL_CDECL);
	e->RegisterGlobalFunction("bool get_TGA_AVAILABLE() property", asFUNCTION(tga_available), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_sample_rate()", asFUNCTION(tga_sample_rate), asCALL_CDECL);
	e->RegisterGlobalFunction("int tga_block_size()", asFUNCTION(tga_block_size), asCALL_CDECL);
	e->RegisterGlobalFunction("bool tga_engine_init_offline(const string&in)", asFUNCTION(tga_engine_init_offline), asCALL_CDECL);
	e->RegisterGlobalFunction("void tga_render(int)", asFUNCTION(tga_render), asCALL_CDECL);
	return true;
}
