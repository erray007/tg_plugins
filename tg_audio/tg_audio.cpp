/* tg_audio - spatial audio engine for tg.
 *
 * Written from scratch. Nothing is carried over from king_audio_engine;
 * legacy_sound is read as a design reference for the Steam Audio call order
 * only. See docs/superpowers/specs/2026-10-05-tg-audio-yeni-motor-design.md
 */

#include <string>
#include "../../src/nvgt_plugin.h"

static std::string tga_version() { return "tg_audio 0.1"; }

plugin_main(nvgt_plugin_shared* shared) {
	prepare_plugin(shared);
	shared->script_engine->RegisterGlobalFunction("string tg_audio_version()",
		asFUNCTION(tga_version), asCALL_CDECL);
	return true;
}
