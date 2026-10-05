#pragma once
/* king_capture.h - master bus capture
 *
 * KING_AUDIO_RECORD swaps the whole output for FMOD's wav writer, so the
 * machine goes silent while it records. That is fine for a fault you can
 * trigger blind, and useless for one you have to hear to provoke: you cannot
 * walk up to the thing that crackles if you cannot hear anything.
 *
 * This taps the master group instead. A pass-through DSP copies its input to
 * its output unchanged and, while capture is on, also copies it into a buffer
 * that was allocated before the first sample arrived. Playback is untouched,
 * the mixer thread does no file I/O and no allocation, and the wav is written
 * from the calling thread when capture stops.
 *
 * Script side:
 *   sound_capture_start("citirti.wav", 60);   // 60 seconds of headroom
 *   ...
 *   sound_capture_stop();
 */

#include <atomic>
#include <cstdio>
#include <cstring>
#include <string>
#include <vector>

static std::vector<float> g_capture_buf;
static std::atomic<size_t> g_capture_pos(0);
static std::atomic<bool> g_capture_active(false);
static std::atomic<bool> g_capture_full(false);
static int g_capture_channels = 2;
static FMOD_DSP* g_capture_dsp = nullptr;
static FMOD_DSP_DESCRIPTION g_capture_dsp_desc;
static std::string g_capture_path;

static FMOD_RESULT F_CALL capture_dsp_process(FMOD_DSP_STATE* state, unsigned int length,
	const FMOD_DSP_BUFFER_ARRAY* inbufferarray, FMOD_DSP_BUFFER_ARRAY* outbufferarray,
	FMOD_BOOL inputsidle, FMOD_DSP_PROCESS_OPERATION op) {
	if (op == FMOD_DSP_PROCESS_QUERY) {
		// Pass the input format straight through; this DSP does not mix.
		if (outbufferarray && inbufferarray) {
			outbufferarray->speakermode = inbufferarray->speakermode;
			outbufferarray->buffernumchannels[0] = inbufferarray->buffernumchannels[0];
		}
		// Keep processing even when the inputs are idle: silence between sounds
		// has to appear in the recording, otherwise the timeline collapses and
		// nothing in the file lines up with when it happened.
		return FMOD_OK;
	}
	if (!inbufferarray || !outbufferarray || !inbufferarray->buffers || !outbufferarray->buffers)
		return FMOD_OK;

	float* in = inbufferarray->buffers[0];
	float* out = outbufferarray->buffers[0];
	int channels = inbufferarray->buffernumchannels[0];
	unsigned int samples = length * (unsigned int)channels;

	if (inputsidle) memset(out, 0, samples * sizeof(float));
	else if (in != out) memcpy(out, in, samples * sizeof(float));

	if (g_capture_active.load(std::memory_order_relaxed)) {
		g_capture_channels = channels;
		size_t pos = g_capture_pos.load(std::memory_order_relaxed);
		if (pos + samples <= g_capture_buf.size()) {
			if (inputsidle) memset(g_capture_buf.data() + pos, 0, samples * sizeof(float));
			else memcpy(g_capture_buf.data() + pos, out, samples * sizeof(float));
			g_capture_pos.store(pos + samples, std::memory_order_relaxed);
		} else {
			// Out of room. Stop recording rather than wrap: a truncated capture
			// is readable, a wrapped one is a lie about when things happened.
			//
			// !!! BURADA DOSYA YAZILAMAZ !!! Bu ses ipligi; fopen/fwrite onu
			// bloklar ve miksi bozar. Bayragi kaldirmakla yetiniyoruz ve oyun
			// ipligi onu gorup stop() cagiriyor (sound_capture_full).
			// stop() zaten "artik kosmuyor ama veri var" durumunu dogru
			// isliyor, yani veri KAYIP DEGIL -- ama bayrak script tarafindan
			// okunmazsa kullanici dolmayi ancak baska bir sey "kayit yok"
			// dediginde anlar, ve o anda Shift+F1 YENI kayit baslatip tamponu
			// sifirlar. Olculdu: kullanici tam bunu yasadi.
			g_capture_active.store(false, std::memory_order_relaxed);
			g_capture_full.store(true, std::memory_order_relaxed);
		}
	}
	return FMOD_OK;
}

static void init_capture_dsp_desc() {
	memset(&g_capture_dsp_desc, 0, sizeof(g_capture_dsp_desc));
	strncpy(g_capture_dsp_desc.name, "King Capture", sizeof(g_capture_dsp_desc.name) - 1);
	g_capture_dsp_desc.version = 0x00010000;
	g_capture_dsp_desc.numinputbuffers = 1;
	g_capture_dsp_desc.numoutputbuffers = 1;
	g_capture_dsp_desc.read = nullptr;
	g_capture_dsp_desc.process = capture_dsp_process;
}

static bool king_capture_start(const std::string& filename, float seconds) {
	if (!g_system) king_init();
	if (!g_system) return false;
	if (g_capture_active.load(std::memory_order_relaxed)) return false;
	if (seconds <= 0.0f) seconds = 60.0f;
	if (seconds > 900.0f) seconds = 900.0f; // 15 minutes of stereo float is ~350 MB

	int rate = 48000;
	FMOD_System_GetSoftwareFormat(g_system, &rate, nullptr, nullptr);
	if (rate <= 0) rate = 48000;

	// The buffer is allocated once and never resized or freed again. The mixer
	// thread reads g_capture_buf while it runs, and there is no cheap way to
	// prove no callback is mid-flight, so reallocating it later would be a race
	// with a crash at the end of it. Its size is therefore fixed by the first
	// start() call; later calls reuse it and record for however long it holds.
	size_t want = (size_t)((double)rate * (double)seconds) * 2;
	if (g_capture_buf.empty()) g_capture_buf.assign(want, 0.0f);
	g_capture_pos.store(0, std::memory_order_relaxed);
	g_capture_full.store(false, std::memory_order_relaxed);
	g_capture_path = filename;

	if (!g_capture_dsp) {
		if (g_capture_dsp_desc.process == nullptr) init_capture_dsp_desc();
		if (FMOD_System_CreateDSP(g_system, &g_capture_dsp_desc, &g_capture_dsp) != FMOD_OK) {
			g_capture_dsp = nullptr;
			return false;
		}
		FMOD_CHANNELGROUP* master = nullptr;
		FMOD_System_GetMasterChannelGroup(g_system, &master);
		if (!master) { FMOD_DSP_Release(g_capture_dsp); g_capture_dsp = nullptr; return false; }
		// At the head, so what lands in the file is what leaves the engine:
		// after the master EQ and after the limiter, both of which are added at
		// the head before this and therefore end up behind it.
		FMOD_ChannelGroup_AddDSP(master, FMOD_CHANNELCONTROL_DSP_HEAD, g_capture_dsp);
	}
	g_capture_active.store(true, std::memory_order_relaxed);
	return true;
}

static bool king_capture_stop() {
	bool was_running = g_capture_active.exchange(false, std::memory_order_relaxed);
	size_t written = g_capture_pos.load(std::memory_order_relaxed);
	if (!was_running && written == 0) return false;
	if (g_capture_path.empty() || written == 0) return false;

	int rate = 48000;
	if (g_system) FMOD_System_GetSoftwareFormat(g_system, &rate, nullptr, nullptr);
	if (rate <= 0) rate = 48000;
	int channels = g_capture_channels > 0 ? g_capture_channels : 2;

	FILE* f = fopen(g_capture_path.c_str(), "wb");
	if (!f) return false;

	unsigned int data_bytes = (unsigned int)(written * 2);
	unsigned int byte_rate = (unsigned int)(rate * channels * 2);
	unsigned short block_align = (unsigned short)(channels * 2);
	unsigned int riff_size = 36 + data_bytes;
	unsigned int fmt_size = 16;
	unsigned short fmt_tag = 1, ch = (unsigned short)channels, bits = 16;
	unsigned int srate = (unsigned int)rate;

	fwrite("RIFF", 1, 4, f); fwrite(&riff_size, 4, 1, f); fwrite("WAVE", 1, 4, f);
	fwrite("fmt ", 1, 4, f); fwrite(&fmt_size, 4, 1, f);
	fwrite(&fmt_tag, 2, 1, f); fwrite(&ch, 2, 1, f); fwrite(&srate, 4, 1, f);
	fwrite(&byte_rate, 4, 1, f); fwrite(&block_align, 2, 1, f); fwrite(&bits, 2, 1, f);
	fwrite("data", 1, 4, f); fwrite(&data_bytes, 4, 1, f);

	std::vector<short> chunk;
	chunk.reserve(4096);
	for (size_t i = 0; i < written; i++) {
		float v = g_capture_buf[i];
		if (v > 1.0f) v = 1.0f;
		if (v < -1.0f) v = -1.0f;
		chunk.push_back((short)(v * 32767.0f));
		if (chunk.size() == 4096) { fwrite(chunk.data(), 2, chunk.size(), f); chunk.clear(); }
	}
	if (!chunk.empty()) fwrite(chunk.data(), 2, chunk.size(), f);
	fclose(f);

	g_capture_pos.store(0, std::memory_order_relaxed);
	// Buffer deliberately kept: see the note in king_capture_start.
	return true;
}

static bool king_capture_is_recording() { return g_capture_active.load(std::memory_order_relaxed); }

// Seconds captured so far, so a script can tell the player how much room is left.
static float king_capture_elapsed() {
	int rate = 48000;
	if (g_system) FMOD_System_GetSoftwareFormat(g_system, &rate, nullptr, nullptr);
	if (rate <= 0) rate = 48000;
	int channels = g_capture_channels > 0 ? g_capture_channels : 2;
	return (float)(g_capture_pos.load(std::memory_order_relaxed) / (size_t)channels) / (float)rate;
}

static void king_capture_shutdown() {
	g_capture_active.store(false, std::memory_order_relaxed);
	if (g_capture_dsp) {
		FMOD_CHANNELGROUP* master = nullptr;
		if (g_system) FMOD_System_GetMasterChannelGroup(g_system, &master);
		if (master) FMOD_ChannelGroup_RemoveDSP(master, g_capture_dsp);
		FMOD_DSP_Release(g_capture_dsp);
		g_capture_dsp = nullptr;
	}
	g_capture_pos.store(0, std::memory_order_relaxed);
}
