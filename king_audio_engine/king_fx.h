#pragma once
/* king_fx.h - FX/DSP effect system */

#include "king_common.h"

// ============================================================================
// FX System
// ============================================================================

struct king_fx_entry {
	// Null while the DSP is waiting to be freed alongside a channel that is
	// still fading out; fx_rebuild() puts a new one back before the next play.
	FMOD_DSP* dsp;
	FMOD_DSP_TYPE type;
	char id[33];
	// The string this effect was created from, kept so the DSP can be rebuilt.
	// Effects cannot simply be moved to the next channel: they have to stay on
	// the old one until its fade-out has finished, and by then the next channel
	// may already be playing.
	std::string spec;
};

// Parse colon-separated string into tokens
static std::vector<std::string> fx_parse_args(const std::string& fx) {
	std::vector<std::string> args;
	std::string token;
	for (size_t i = 0; i < fx.size(); i++) {
		if (fx[i] == ':') {
			args.push_back(token);
			token.clear();
		} else {
			token += fx[i];
		}
	}
	if (!token.empty()) args.push_back(token);
	return args;
}

// Create an FMOD DSP from effect name and parameters, returns the DSP and its type
static FMOD_DSP* fx_create_dsp(const std::vector<std::string>& args, size_t start_idx, FMOD_DSP_TYPE& out_type) {
	if (start_idx >= args.size() || !g_system) return nullptr;
	const std::string& name = args[start_idx];
	FMOD_DSP* dsp = nullptr;
	FMOD_DSP_TYPE type = FMOD_DSP_TYPE_UNKNOWN;

	if (name == "reverb") {
		type = FMOD_DSP_TYPE_SFXREVERB;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		if (args.size() > start_idx + 1) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_SFXREVERB_DECAYTIME,          strtof(args[start_idx+1].c_str(), nullptr));
		if (args.size() > start_idx + 2) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_SFXREVERB_EARLYDELAY,         strtof(args[start_idx+2].c_str(), nullptr));
		if (args.size() > start_idx + 3) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_SFXREVERB_LATEDELAY,          strtof(args[start_idx+3].c_str(), nullptr));
		if (args.size() > start_idx + 4) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_SFXREVERB_HFREFERENCE,        strtof(args[start_idx+4].c_str(), nullptr));
		if (args.size() > start_idx + 5) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_SFXREVERB_HFDECAYRATIO,       strtof(args[start_idx+5].c_str(), nullptr));
		if (args.size() > start_idx + 6) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_SFXREVERB_DIFFUSION,          strtof(args[start_idx+6].c_str(), nullptr));
		if (args.size() > start_idx + 7) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_SFXREVERB_DENSITY,            strtof(args[start_idx+7].c_str(), nullptr));
		if (args.size() > start_idx + 8) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_SFXREVERB_LOWSHELFFREQUENCY,  strtof(args[start_idx+8].c_str(), nullptr));
		if (args.size() > start_idx + 9) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_SFXREVERB_LOWSHELFGAIN,       strtof(args[start_idx+9].c_str(), nullptr));
		if (args.size() > start_idx + 10) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_SFXREVERB_HIGHCUT,            strtof(args[start_idx+10].c_str(), nullptr));
		if (args.size() > start_idx + 11) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_SFXREVERB_EARLYLATEMIX,       strtof(args[start_idx+11].c_str(), nullptr));
		if (args.size() > start_idx + 12) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_SFXREVERB_WETLEVEL,           strtof(args[start_idx+12].c_str(), nullptr));
		if (args.size() > start_idx + 13) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_SFXREVERB_DRYLEVEL,           strtof(args[start_idx+13].c_str(), nullptr));
	} else if (name == "echo") {
		type = FMOD_DSP_TYPE_ECHO;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		if (args.size() > start_idx + 1) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_ECHO_DELAY,    strtof(args[start_idx+1].c_str(), nullptr));
		if (args.size() > start_idx + 2) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_ECHO_FEEDBACK, strtof(args[start_idx+2].c_str(), nullptr));
		if (args.size() > start_idx + 3) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_ECHO_DRYLEVEL, strtof(args[start_idx+3].c_str(), nullptr));
		if (args.size() > start_idx + 4) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_ECHO_WETLEVEL, strtof(args[start_idx+4].c_str(), nullptr));
	} else if (name == "chorus") {
		type = FMOD_DSP_TYPE_CHORUS;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		if (args.size() > start_idx + 1) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_CHORUS_MIX,   strtof(args[start_idx+1].c_str(), nullptr));
		if (args.size() > start_idx + 2) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_CHORUS_RATE,  strtof(args[start_idx+2].c_str(), nullptr));
		if (args.size() > start_idx + 3) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_CHORUS_DEPTH, strtof(args[start_idx+3].c_str(), nullptr));
	} else if (name == "flange") {
		type = FMOD_DSP_TYPE_FLANGE;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		if (args.size() > start_idx + 1) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_FLANGE_MIX,   strtof(args[start_idx+1].c_str(), nullptr));
		if (args.size() > start_idx + 2) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_FLANGE_DEPTH, strtof(args[start_idx+2].c_str(), nullptr));
		if (args.size() > start_idx + 3) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_FLANGE_RATE,  strtof(args[start_idx+3].c_str(), nullptr));
	} else if (name == "distortion") {
		type = FMOD_DSP_TYPE_DISTORTION;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		if (args.size() > start_idx + 1) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_DISTORTION_LEVEL, strtof(args[start_idx+1].c_str(), nullptr));
	} else if (name == "lowpass") {
		type = FMOD_DSP_TYPE_LOWPASS;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		if (args.size() > start_idx + 1) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_LOWPASS_CUTOFF,    strtof(args[start_idx+1].c_str(), nullptr));
		if (args.size() > start_idx + 2) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_LOWPASS_RESONANCE, strtof(args[start_idx+2].c_str(), nullptr));
	} else if (name == "highpass") {
		type = FMOD_DSP_TYPE_HIGHPASS;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		if (args.size() > start_idx + 1) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_HIGHPASS_CUTOFF,    strtof(args[start_idx+1].c_str(), nullptr));
		if (args.size() > start_idx + 2) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_HIGHPASS_RESONANCE, strtof(args[start_idx+2].c_str(), nullptr));
	} else if (name == "compressor") {
		type = FMOD_DSP_TYPE_COMPRESSOR;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		if (args.size() > start_idx + 1) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_COMPRESSOR_THRESHOLD,  strtof(args[start_idx+1].c_str(), nullptr));
		if (args.size() > start_idx + 2) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_COMPRESSOR_RATIO,      strtof(args[start_idx+2].c_str(), nullptr));
		if (args.size() > start_idx + 3) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_COMPRESSOR_ATTACK,     strtof(args[start_idx+3].c_str(), nullptr));
		if (args.size() > start_idx + 4) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_COMPRESSOR_RELEASE,    strtof(args[start_idx+4].c_str(), nullptr));
		if (args.size() > start_idx + 5) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_COMPRESSOR_GAINMAKEUP, strtof(args[start_idx+5].c_str(), nullptr));
	} else if (name == "pitchshift") {
		type = FMOD_DSP_TYPE_PITCHSHIFT;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		if (args.size() > start_idx + 1) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_PITCHSHIFT_PITCH, strtof(args[start_idx+1].c_str(), nullptr));
		if (args.size() > start_idx + 2) FMOD_DSP_SetParameterInt(dsp, FMOD_DSP_PITCHSHIFT_FFTSIZE, strtol(args[start_idx+2].c_str(), nullptr, 10));
		if (args.size() > start_idx + 3) FMOD_DSP_SetParameterInt(dsp, FMOD_DSP_PITCHSHIFT_OVERLAP, strtol(args[start_idx+3].c_str(), nullptr, 10));
	} else if (name == "tremolo") {
		type = FMOD_DSP_TYPE_TREMOLO;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		if (args.size() > start_idx + 1) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_TREMOLO_FREQUENCY, strtof(args[start_idx+1].c_str(), nullptr));
		if (args.size() > start_idx + 2) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_TREMOLO_DEPTH,     strtof(args[start_idx+2].c_str(), nullptr));
		if (args.size() > start_idx + 3) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_TREMOLO_SHAPE, strtof(args[start_idx+3].c_str(), nullptr));
		if (args.size() > start_idx + 4) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_TREMOLO_SKEW, strtof(args[start_idx+4].c_str(), nullptr));
		if (args.size() > start_idx + 5) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_TREMOLO_DUTY, strtof(args[start_idx+5].c_str(), nullptr));
		if (args.size() > start_idx + 6) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_TREMOLO_SQUARE, strtof(args[start_idx+6].c_str(), nullptr));
		if (args.size() > start_idx + 7) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_TREMOLO_PHASE, strtof(args[start_idx+7].c_str(), nullptr));
		if (args.size() > start_idx + 8) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_TREMOLO_SPREAD, strtof(args[start_idx+8].c_str(), nullptr));
	} else if (name == "normalize") {
		type = FMOD_DSP_TYPE_NORMALIZE;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		if (args.size() > start_idx + 1) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_NORMALIZE_FADETIME,  strtof(args[start_idx+1].c_str(), nullptr));
		if (args.size() > start_idx + 2) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_NORMALIZE_THRESHOLD, strtof(args[start_idx+2].c_str(), nullptr));
		if (args.size() > start_idx + 3) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_NORMALIZE_MAXAMP,    strtof(args[start_idx+3].c_str(), nullptr));
	} else if (name == "limiter") {
		type = FMOD_DSP_TYPE_LIMITER;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		if (args.size() > start_idx + 1) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_LIMITER_RELEASETIME,    strtof(args[start_idx+1].c_str(), nullptr));
		if (args.size() > start_idx + 2) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_LIMITER_CEILING,        strtof(args[start_idx+2].c_str(), nullptr));
		if (args.size() > start_idx + 3) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_LIMITER_MAXIMIZERGAIN,  strtof(args[start_idx+3].c_str(), nullptr));
	} else if (name == "parameq") {
		type = FMOD_DSP_TYPE_PARAMEQ;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		if (args.size() > start_idx + 1) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_PARAMEQ_CENTER,    strtof(args[start_idx+1].c_str(), nullptr));
		if (args.size() > start_idx + 2) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_PARAMEQ_BANDWIDTH, strtof(args[start_idx+2].c_str(), nullptr));
		if (args.size() > start_idx + 3) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_PARAMEQ_GAIN,      strtof(args[start_idx+3].c_str(), nullptr));
	} else if (name == "three_eq") {
		type = FMOD_DSP_TYPE_THREE_EQ;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		if (args.size() > start_idx + 1) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_THREE_EQ_LOWGAIN,       strtof(args[start_idx+1].c_str(), nullptr));
		if (args.size() > start_idx + 2) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_THREE_EQ_MIDGAIN,       strtof(args[start_idx+2].c_str(), nullptr));
		if (args.size() > start_idx + 3) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_THREE_EQ_HIGHGAIN,      strtof(args[start_idx+3].c_str(), nullptr));
		if (args.size() > start_idx + 4) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_THREE_EQ_LOWCROSSOVER,  strtof(args[start_idx+4].c_str(), nullptr));
		if (args.size() > start_idx + 5) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_THREE_EQ_HIGHCROSSOVER, strtof(args[start_idx+5].c_str(), nullptr));
		if (args.size() > start_idx + 6) FMOD_DSP_SetParameterInt(dsp, FMOD_DSP_THREE_EQ_CROSSOVERSLOPE, strtol(args[start_idx+6].c_str(), nullptr, 10));
	} else if (name == "fader") {
		type = FMOD_DSP_TYPE_FADER;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		if (args.size() > start_idx + 1) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_FADER_GAIN, strtof(args[start_idx+1].c_str(), nullptr));
	} else if (name == "volume") {
		// Legacy-compatible: linear volume 0-1 -> dB fader
		type = FMOD_DSP_TYPE_FADER;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		if (args.size() > start_idx + 1) {
			float vol = strtof(args[start_idx+1].c_str(), nullptr);
			if (vol <= 0.0f) vol = 0.0001f;
			float db = 20.0f * log10f(vol);
			FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_FADER_GAIN, db);
		}
	} else if (name == "lvolume") {
		// Legacy-compatible: logarithmic volume, direct linear amplitude
		type = FMOD_DSP_TYPE_FADER;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		if (args.size() > start_idx + 1) {
			float amp = strtof(args[start_idx+1].c_str(), nullptr);
			if (amp <= 0.0f) amp = 0.0001f;
			float db = 20.0f * log10f(amp);
			FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_FADER_GAIN, db);
		}
	} else if (name == "freeverb") {
		// Legacy-compatible: dry:wet:roomsize:damp:width -> mapped to SFXREVERB
		type = FMOD_DSP_TYPE_SFXREVERB;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		float dry_mix = (args.size() > start_idx + 1) ? strtof(args[start_idx+1].c_str(), nullptr) : 1.0f;
		float wet_mix = (args.size() > start_idx + 2) ? strtof(args[start_idx+2].c_str(), nullptr) : 0.5f;
		float roomsize = (args.size() > start_idx + 3) ? strtof(args[start_idx+3].c_str(), nullptr) : 0.5f;
		float damp = (args.size() > start_idx + 4) ? strtof(args[start_idx+4].c_str(), nullptr) : 0.5f;
		float width = (args.size() > start_idx + 5) ? strtof(args[start_idx+5].c_str(), nullptr) : 1.0f;
		// Map freeverb params to SFXREVERB
		FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_SFXREVERB_DECAYTIME, 200.0f + roomsize * 7800.0f);  // 200-8000ms
		FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_SFXREVERB_DIFFUSION, width * 100.0f);
		FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_SFXREVERB_DENSITY, 80.0f);
		FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_SFXREVERB_HIGHCUT, 1000.0f + (1.0f - damp) * 19000.0f);  // damp high -> less highs
		FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_SFXREVERB_WETLEVEL, -80.0f + wet_mix * 80.0f);  // 0->-80dB, 1->0dB
		FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_SFXREVERB_DRYLEVEL, -80.0f + dry_mix * 80.0f);
	} else if (name == "delay") {
		// FMOD delay: ch0:ch1:maxdelay
		type = FMOD_DSP_TYPE_DELAY;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		if (args.size() > start_idx + 1) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_DELAY_CH0, strtof(args[start_idx+1].c_str(), nullptr));
		if (args.size() > start_idx + 2) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_DELAY_CH1, strtof(args[start_idx+2].c_str(), nullptr));
		if (args.size() > start_idx + 3) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_DELAY_MAXDELAY, strtof(args[start_idx+3].c_str(), nullptr));
	} else if (name == "itlowpass") {
		type = FMOD_DSP_TYPE_ITLOWPASS;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		if (args.size() > start_idx + 1) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_ITLOWPASS_CUTOFF, strtof(args[start_idx+1].c_str(), nullptr));
		if (args.size() > start_idx + 2) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_ITLOWPASS_RESONANCE, strtof(args[start_idx+2].c_str(), nullptr));
	} else if (name == "lowpass_simple") {
		type = FMOD_DSP_TYPE_LOWPASS_SIMPLE;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		if (args.size() > start_idx + 1) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_LOWPASS_SIMPLE_CUTOFF, strtof(args[start_idx+1].c_str(), nullptr));
	} else if (name == "highpass_simple") {
		type = FMOD_DSP_TYPE_HIGHPASS_SIMPLE;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		if (args.size() > start_idx + 1) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_HIGHPASS_SIMPLE_CUTOFF, strtof(args[start_idx+1].c_str(), nullptr));
	} else if (name == "itecho") {
		// IT-style echo: wetdrymix:feedback:leftdelay:rightdelay:pandelay
		type = FMOD_DSP_TYPE_ITECHO;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		if (args.size() > start_idx + 1) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_ITECHO_WETDRYMIX, strtof(args[start_idx+1].c_str(), nullptr));
		if (args.size() > start_idx + 2) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_ITECHO_FEEDBACK, strtof(args[start_idx+2].c_str(), nullptr));
		if (args.size() > start_idx + 3) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_ITECHO_LEFTDELAY, strtof(args[start_idx+3].c_str(), nullptr));
		if (args.size() > start_idx + 4) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_ITECHO_RIGHTDELAY, strtof(args[start_idx+4].c_str(), nullptr));
		if (args.size() > start_idx + 5) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_ITECHO_PANDELAY, strtof(args[start_idx+5].c_str(), nullptr));
	} else if (name == "echo4") {
		// Legacy-compatible echo4: dry:wet:feedback:delay:stereo -> mapped to FMOD echo
		type = FMOD_DSP_TYPE_ECHO;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		if (args.size() > start_idx + 1) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_ECHO_DRYLEVEL, strtof(args[start_idx+1].c_str(), nullptr));
		if (args.size() > start_idx + 2) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_ECHO_WETLEVEL, strtof(args[start_idx+2].c_str(), nullptr));
		if (args.size() > start_idx + 3) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_ECHO_FEEDBACK, strtof(args[start_idx+3].c_str(), nullptr));
		if (args.size() > start_idx + 4) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_ECHO_DELAY, strtof(args[start_idx+4].c_str(), nullptr));
	} else if (name == "oscillator") {
		type = FMOD_DSP_TYPE_OSCILLATOR;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		if (args.size() > start_idx + 1) FMOD_DSP_SetParameterInt(dsp, FMOD_DSP_OSCILLATOR_TYPE, strtol(args[start_idx+1].c_str(), nullptr, 10));
		if (args.size() > start_idx + 2) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_OSCILLATOR_RATE, strtof(args[start_idx+2].c_str(), nullptr));
	} else if (name == "multiband_eq") {
		// multiband_eq:filter_a:freq_a:q_a:gain_a:filter_b:freq_b:q_b:gain_b:...
		type = FMOD_DSP_TYPE_MULTIBAND_EQ;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		// Band A
		if (args.size() > start_idx + 1) FMOD_DSP_SetParameterInt(dsp, FMOD_DSP_MULTIBAND_EQ_A_FILTER, strtol(args[start_idx+1].c_str(), nullptr, 10));
		if (args.size() > start_idx + 2) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_MULTIBAND_EQ_A_FREQUENCY, strtof(args[start_idx+2].c_str(), nullptr));
		if (args.size() > start_idx + 3) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_MULTIBAND_EQ_A_Q, strtof(args[start_idx+3].c_str(), nullptr));
		if (args.size() > start_idx + 4) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_MULTIBAND_EQ_A_GAIN, strtof(args[start_idx+4].c_str(), nullptr));
		// Band B
		if (args.size() > start_idx + 5) FMOD_DSP_SetParameterInt(dsp, FMOD_DSP_MULTIBAND_EQ_B_FILTER, strtol(args[start_idx+5].c_str(), nullptr, 10));
		if (args.size() > start_idx + 6) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_MULTIBAND_EQ_B_FREQUENCY, strtof(args[start_idx+6].c_str(), nullptr));
		if (args.size() > start_idx + 7) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_MULTIBAND_EQ_B_Q, strtof(args[start_idx+7].c_str(), nullptr));
		if (args.size() > start_idx + 8) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_MULTIBAND_EQ_B_GAIN, strtof(args[start_idx+8].c_str(), nullptr));
		// Band C
		if (args.size() > start_idx + 9) FMOD_DSP_SetParameterInt(dsp, FMOD_DSP_MULTIBAND_EQ_C_FILTER, strtol(args[start_idx+9].c_str(), nullptr, 10));
		if (args.size() > start_idx + 10) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_MULTIBAND_EQ_C_FREQUENCY, strtof(args[start_idx+10].c_str(), nullptr));
		if (args.size() > start_idx + 11) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_MULTIBAND_EQ_C_Q, strtof(args[start_idx+11].c_str(), nullptr));
		if (args.size() > start_idx + 12) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_MULTIBAND_EQ_C_GAIN, strtof(args[start_idx+12].c_str(), nullptr));
		// Band D
		if (args.size() > start_idx + 13) FMOD_DSP_SetParameterInt(dsp, FMOD_DSP_MULTIBAND_EQ_D_FILTER, strtol(args[start_idx+13].c_str(), nullptr, 10));
		if (args.size() > start_idx + 14) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_MULTIBAND_EQ_D_FREQUENCY, strtof(args[start_idx+14].c_str(), nullptr));
		if (args.size() > start_idx + 15) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_MULTIBAND_EQ_D_Q, strtof(args[start_idx+15].c_str(), nullptr));
		if (args.size() > start_idx + 16) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_MULTIBAND_EQ_D_GAIN, strtof(args[start_idx+16].c_str(), nullptr));
		// Band E
		if (args.size() > start_idx + 17) FMOD_DSP_SetParameterInt(dsp, FMOD_DSP_MULTIBAND_EQ_E_FILTER, strtol(args[start_idx+17].c_str(), nullptr, 10));
		if (args.size() > start_idx + 18) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_MULTIBAND_EQ_E_FREQUENCY, strtof(args[start_idx+18].c_str(), nullptr));
		if (args.size() > start_idx + 19) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_MULTIBAND_EQ_E_Q, strtof(args[start_idx+19].c_str(), nullptr));
		if (args.size() > start_idx + 20) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_MULTIBAND_EQ_E_GAIN, strtof(args[start_idx+20].c_str(), nullptr));
	} else if (name == "bandpass") {
		// Legacy-compatible: freq:q:gain -> multiband_eq band A as bandpass
		type = FMOD_DSP_TYPE_MULTIBAND_EQ;
		if (FMOD_System_CreateDSPByType(g_system, type, &dsp) != FMOD_OK) return nullptr;
		FMOD_DSP_SetParameterInt(dsp, FMOD_DSP_MULTIBAND_EQ_A_FILTER, FMOD_DSP_MULTIBAND_EQ_FILTER_BANDPASS);
		if (args.size() > start_idx + 1) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_MULTIBAND_EQ_A_FREQUENCY, strtof(args[start_idx+1].c_str(), nullptr));
		if (args.size() > start_idx + 2) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_MULTIBAND_EQ_A_Q, strtof(args[start_idx+2].c_str(), nullptr));
		if (args.size() > start_idx + 3) FMOD_DSP_SetParameterFloat(dsp, FMOD_DSP_MULTIBAND_EQ_A_GAIN, strtof(args[start_idx+3].c_str(), nullptr));
	} else {
		return nullptr;
	}

	out_type = type;
	return dsp;
}

// Apply set_fx logic on a vector of effects, adding/removing DSP from an FMOD channel or channel group
// target_add_dsp / target_remove_dsp are function pointers for polymorphism between Channel and ChannelGroup
// Returns effect index on success, -1 on failure
typedef FMOD_RESULT (F_CALL *fn_add_dsp)(void* target, int index, FMOD_DSP* dsp);
typedef FMOD_RESULT (F_CALL *fn_remove_dsp)(void* target, FMOD_DSP* dsp);

static int fx_set_impl(std::vector<king_fx_entry>& effects, void* target,
                        fn_add_dsp add_fn, fn_remove_dsp remove_fn,
                        const std::string& fx, int idx) {

	// Empty string: remove effect at idx (or all if idx == -1)
	if (fx.empty()) {
		if (!target) return -1;
		if (idx >= 0 && idx < (int)effects.size()) {
			if (effects[idx].dsp) {
				remove_fn(target, effects[idx].dsp);
				FMOD_DSP_Release(effects[idx].dsp);
			}
			effects.erase(effects.begin() + idx);
			return 1;
		} else if (idx == -1) {
			for (auto& e : effects) {
				if (!e.dsp) continue;
				remove_fn(target, e.dsp);
				FMOD_DSP_Release(e.dsp);
			}
			effects.clear();
			return 1;
		}
		return -1;
	}

	auto args = fx_parse_args(fx);
	if (args.empty()) return -1;

	// If first arg starts with '$' and is the only arg, remove all effects with that ID
	if (args.size() == 1 && args[0].size() > 0 && args[0][0] == '$') {
		for (int i = (int)effects.size() - 1; i >= 0; i--) {
			if (strncmp(effects[i].id, args[0].c_str(), 32) == 0) {
				if (target && effects[i].dsp) remove_fn(target, effects[i].dsp);
				if (effects[i].dsp) FMOD_DSP_Release(effects[i].dsp);
				effects.erase(effects.begin() + i);
			}
		}
		return 1;
	}

	// Check if first arg is an ID (starts with '$')
	std::string effect_id;
	size_t effect_start = 0;
	if (args[0].size() > 0 && args[0][0] == '$') {
		effect_id = args[0];
		effect_start = 1;
	}

	// Find existing effect with this ID
	int id_idx = -1;
	if (!effect_id.empty()) {
		for (int i = 0; i < (int)effects.size(); i++) {
			if (strncmp(effects[i].id, effect_id.c_str(), 32) == 0) {
				id_idx = i;
				break;
			}
		}
	}

	// If an existing effect with same ID exists, update parameters in-place (no DSP recreation)
	if (id_idx >= 0) {
		FMOD_DSP_TYPE new_type = FMOD_DSP_TYPE_UNKNOWN;
		FMOD_DSP* existing = effects[id_idx].dsp;
		// Parse the effect name to check type matches
		if (effect_start >= args.size()) return -1;
		// Build a temporary DSP just to get the type, then apply params to existing
		FMOD_DSP* tmp = fx_create_dsp(args, effect_start, new_type);
		if (!tmp) return -1;
		if (effects[id_idx].type != new_type) {
			FMOD_DSP_Release(tmp);
			return -1;
		}
		// Copy parameters from tmp to existing DSP
		int num_params = 0;
		FMOD_DSP_GetNumParameters(tmp, &num_params);
		for (int p = 0; p < num_params; p++) {
			FMOD_DSP_PARAMETER_DESC* desc = nullptr;
			FMOD_DSP_GetParameterInfo(tmp, p, &desc);
			if (!desc) continue;
			if (desc->type == FMOD_DSP_PARAMETER_TYPE_FLOAT) {
				float val = 0;
				FMOD_DSP_GetParameterFloat(tmp, p, &val, nullptr, 0);
				FMOD_DSP_SetParameterFloat(existing, p, val);
			} else if (desc->type == FMOD_DSP_PARAMETER_TYPE_INT) {
				int val = 0;
				FMOD_DSP_GetParameterInt(tmp, p, &val, nullptr, 0);
				FMOD_DSP_SetParameterInt(existing, p, val);
			} else if (desc->type == FMOD_DSP_PARAMETER_TYPE_BOOL) {
				FMOD_BOOL val = 0;
				FMOD_DSP_GetParameterBool(tmp, p, &val, nullptr, 0);
				FMOD_DSP_SetParameterBool(existing, p, val);
			}
		}
		FMOD_DSP_Release(tmp);
		return id_idx;
	}

	// Create the DSP
	FMOD_DSP_TYPE type = FMOD_DSP_TYPE_UNKNOWN;
	FMOD_DSP* dsp = fx_create_dsp(args, effect_start, type);
	if (!dsp) return -1;

	// New effect
	king_fx_entry entry;
	entry.dsp = dsp;
	entry.type = type;
	entry.spec = fx;
	memset(entry.id, 0, sizeof(entry.id));
	if (!effect_id.empty())
		strncpy(entry.id, effect_id.c_str(), 32);

	if (target) {
		FMOD_RESULT result = add_fn(target, (int)effects.size(), dsp);
		if (result != FMOD_OK) {
			FMOD_DSP_Release(dsp);
			return -1;
		}
	}

	if (idx >= 0 && idx < (int)effects.size()) {
		effects.insert(effects.begin() + idx, entry);
		return idx;
	}
	effects.push_back(entry);
	return (int)effects.size() - 1;
}

// Rebuilds any effect whose DSP was handed over to the pending-release queue.
//
// An effect has to stay on its channel for the whole of that channel's fade-out
// - pulling a reverb off mid-tail is a step in the waveform like any other, and
// measured over ten stop/play cycles it left 9 discontinuities of 18 to 22
// percent of full scale. So the old DSP goes with the old channel, and this
// makes a fresh one from the string the effect was created from. The vector
// keeps its shape, so the indices set_fx() handed out stay valid.
static void fx_rebuild(std::vector<king_fx_entry>& effects) {
	for (auto& e : effects) {
		if (e.dsp || e.spec.empty()) continue;
		auto args = fx_parse_args(e.spec);
		size_t start = (!args.empty() && !args[0].empty() && args[0][0] == '$') ? 1 : 0;
		FMOD_DSP_TYPE type = FMOD_DSP_TYPE_UNKNOWN;
		e.dsp = fx_create_dsp(args, start, type);
		if (e.dsp) e.type = type;
	}
}

// Wrappers to cast Channel/ChannelGroup to the right FMOD function signatures
static FMOD_RESULT F_CALL fx_channel_add_dsp(void* target, int index, FMOD_DSP* dsp) {
	return FMOD_Channel_AddDSP((FMOD_CHANNEL*)target, index, dsp);
}
static FMOD_RESULT F_CALL fx_channel_remove_dsp(void* target, FMOD_DSP* dsp) {
	return FMOD_Channel_RemoveDSP((FMOD_CHANNEL*)target, dsp);
}
static FMOD_RESULT F_CALL fx_channelgroup_add_dsp(void* target, int index, FMOD_DSP* dsp) {
	return FMOD_ChannelGroup_AddDSP((FMOD_CHANNELGROUP*)target, index, dsp);
}
static FMOD_RESULT F_CALL fx_channelgroup_remove_dsp(void* target, FMOD_DSP* dsp) {
	return FMOD_ChannelGroup_RemoveDSP((FMOD_CHANNELGROUP*)target, dsp);
}

static void fx_cleanup(std::vector<king_fx_entry>& effects) {
	for (auto& e : effects) {
		if (e.dsp) FMOD_DSP_Release(e.dsp);
	}
	effects.clear();
}

// Try to load file content from a pack_interface (king_pack or king_virtual_pack)
static bool try_load_from_pack(pack_interface* pi, const std::string& filename, std::string& out_data) {
	if (!pi || !pi->get_is_active()) return false;
	if (auto* kp = dynamic_cast<king_pack*>(pi)) {
		if (!kp->file_exists(filename)) return false;
		out_data = kp->get_file_content(filename);
		return !out_data.empty();
	}
	if (auto* vp = dynamic_cast<king_virtual_pack*>(pi)) {
		if (!vp->file_exists(filename)) return false;
		out_data = vp->get_file_content(filename);
		return !out_data.empty();
	}
	return false;
}
