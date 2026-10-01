#pragma once
/* king_opus.h - Opus codec system (ID-based, thread-safe)
 * Features: VBR, FEC, DTX, frame buffering, float & int16 PCM support.
 * Modeled after encoder_plugin for VoIP performance.
 */

#include "king_common.h"

// ============================================================================
// Opus Codec -- ID-based encoder/decoder system
// ============================================================================

struct opus_enc_state {
	OpusEncoder* encoder;
	int sample_rate;
	int channels;
	int bitrate;
	int frame_size; // samples per channel per frame
	std::vector<float> input_buffer; // frame buffering for real-time streaming
	std::mutex mtx;
};

struct opus_dec_state {
	OpusDecoder* decoder;
	int sample_rate;
	int channels;
	int frame_size;
	std::mutex mtx;
};

static std::unordered_map<int, std::unique_ptr<opus_enc_state>> g_opus_encoders;
static std::unordered_map<int, std::unique_ptr<opus_dec_state>> g_opus_decoders;
static std::mutex g_opus_enc_map_mtx;
static std::mutex g_opus_dec_map_mtx;
static int g_next_enc_id = 1;
static int g_next_dec_id = 1;

// ---------------------------------------------------------------------------
// Encoder
// ---------------------------------------------------------------------------

// opus_encoder_create(sample_rate, channels, bitrate = 24000, frame_ms = 20)
// Returns encoder ID (>0) on success, 0 on failure.
static int script_opus_encoder_create(int sample_rate, int channels, int bitrate, int frame_ms) {
	if (channels < 1 || channels > 2) return 0;
	if (sample_rate != 8000 && sample_rate != 12000 && sample_rate != 16000 && sample_rate != 24000 && sample_rate != 48000) return 0;
	int err = 0;
	OpusEncoder* enc = opus_encoder_create(sample_rate, channels, OPUS_APPLICATION_VOIP, &err);
	if (err != OPUS_OK || !enc) return 0;
	// VoIP-optimized defaults (from encoder_plugin)
	opus_encoder_ctl(enc, OPUS_SET_BITRATE(bitrate));
	opus_encoder_ctl(enc, OPUS_SET_VBR(1));
	opus_encoder_ctl(enc, OPUS_SET_COMPLEXITY(6));
	opus_encoder_ctl(enc, OPUS_SET_SIGNAL(OPUS_SIGNAL_VOICE));
	opus_encoder_ctl(enc, OPUS_SET_INBAND_FEC(1));
	opus_encoder_ctl(enc, OPUS_SET_DTX(1));
	opus_encoder_ctl(enc, OPUS_SET_PACKET_LOSS_PERC(5));
	int frame_size = sample_rate * frame_ms / 1000;
	auto st = std::make_unique<opus_enc_state>();
	st->encoder = enc;
	st->sample_rate = sample_rate;
	st->channels = channels;
	st->bitrate = bitrate;
	st->frame_size = frame_size;
	std::lock_guard<std::mutex> lock(g_opus_enc_map_mtx);
	int id = g_next_enc_id++;
	g_opus_encoders[id] = std::move(st);
	return id;
}

static bool script_opus_encoder_destroy(int id) {
	std::lock_guard<std::mutex> lock(g_opus_enc_map_mtx);
	auto it = g_opus_encoders.find(id);
	if (it == g_opus_encoders.end()) return false;
	{
		std::lock_guard<std::mutex> inner(it->second->mtx);
		opus_encoder_destroy(it->second->encoder);
	}
	g_opus_encoders.erase(it);
	return true;
}

// opus_encode(id, pcm_data) -- encode PCM16 string to opus packets.
// Input: raw PCM16 LE bytes. Output: length-prefixed opus packets concatenated.
// Internally converts int16 -> float for opus_encode_float.
static std::string script_opus_encode(int id, const std::string& pcm_data) {
	opus_enc_state* st = nullptr;
	{
		std::lock_guard<std::mutex> lock(g_opus_enc_map_mtx);
		auto it = g_opus_encoders.find(id);
		if (it == g_opus_encoders.end()) return "";
		st = it->second.get();
	}
	std::lock_guard<std::mutex> lock(st->mtx);
	// Convert int16 PCM to float and append to input buffer
	const opus_int16* samples = (const opus_int16*)pcm_data.data();
	int num_samples = (int)(pcm_data.size() / sizeof(opus_int16));
	st->input_buffer.reserve(st->input_buffer.size() + num_samples);
	for (int i = 0; i < num_samples; i++) {
		st->input_buffer.push_back((float)samples[i] / 32768.0f);
	}
	// Encode all complete frames. Walk the buffer with an offset and erase once at
	// the end — erasing from the front per frame is O(n) each, O(n^2) when a large
	// backlog (e.g. after a game stall) arrives in one call.
	int samples_per_frame = st->frame_size * st->channels;
	std::string result;
	unsigned char packet[4000];
	size_t offset = 0;
	while (st->input_buffer.size() - offset >= (size_t)samples_per_frame) {
		opus_int32 len = opus_encode_float(st->encoder, st->input_buffer.data() + offset, st->frame_size, packet, sizeof(packet));
		offset += samples_per_frame;
		if (len > 0) {
			unsigned short plen = (unsigned short)len;
			result.append((const char*)&plen, 2);
			result.append((const char*)packet, len);
		}
	}
	if (offset > 0)
		st->input_buffer.erase(st->input_buffer.begin(), st->input_buffer.begin() + offset);
	return result;
}

// opus_encode_float(id, float[]@) -- encode float array directly (VoIP streaming style).
// Returns compressed string (length-prefixed packets).
static std::string script_opus_encode_float(int id, CScriptArray* arr) {
	if (!arr || arr->GetSize() == 0) return "";
	opus_enc_state* st = nullptr;
	{
		std::lock_guard<std::mutex> lock(g_opus_enc_map_mtx);
		auto it = g_opus_encoders.find(id);
		if (it == g_opus_encoders.end()) return "";
		st = it->second.get();
	}
	std::lock_guard<std::mutex> lock(st->mtx);
	float* data = (float*)arr->GetBuffer();
	int count = (int)arr->GetSize();
	st->input_buffer.insert(st->input_buffer.end(), data, data + count);
	int samples_per_frame = st->frame_size * st->channels;
	// Limit buffer to 4 frames max
	if ((int)st->input_buffer.size() > samples_per_frame * 4) {
		st->input_buffer.erase(st->input_buffer.begin(),
			st->input_buffer.end() - samples_per_frame);
	}
	std::string result;
	unsigned char packet[4000];
	size_t offset = 0;
	while (st->input_buffer.size() - offset >= (size_t)samples_per_frame) {
		opus_int32 len = opus_encode_float(st->encoder, st->input_buffer.data() + offset, st->frame_size, packet, sizeof(packet));
		offset += samples_per_frame;
		if (len > 0) {
			unsigned short plen = (unsigned short)len;
			result.append((const char*)&plen, 2);
			result.append((const char*)packet, len);
		}
	}
	if (offset > 0)
		st->input_buffer.erase(st->input_buffer.begin(), st->input_buffer.begin() + offset);
	return result;
}

// ---------------------------------------------------------------------------
// Encoder control functions
// ---------------------------------------------------------------------------

static bool script_opus_encoder_set_bitrate(int id, int bitrate) {
	std::lock_guard<std::mutex> lock(g_opus_enc_map_mtx);
	auto it = g_opus_encoders.find(id);
	if (it == g_opus_encoders.end()) return false;
	std::lock_guard<std::mutex> inner(it->second->mtx);
	opus_encoder_ctl(it->second->encoder, OPUS_SET_BITRATE(bitrate));
	it->second->bitrate = bitrate;
	return true;
}

static bool script_opus_encoder_set_complexity(int id, int complexity) {
	if (complexity < 0 || complexity > 10) return false;
	std::lock_guard<std::mutex> lock(g_opus_enc_map_mtx);
	auto it = g_opus_encoders.find(id);
	if (it == g_opus_encoders.end()) return false;
	std::lock_guard<std::mutex> inner(it->second->mtx);
	return opus_encoder_ctl(it->second->encoder, OPUS_SET_COMPLEXITY(complexity)) == OPUS_OK;
}

static bool script_opus_encoder_set_fec(int id, bool enable) {
	std::lock_guard<std::mutex> lock(g_opus_enc_map_mtx);
	auto it = g_opus_encoders.find(id);
	if (it == g_opus_encoders.end()) return false;
	std::lock_guard<std::mutex> inner(it->second->mtx);
	return opus_encoder_ctl(it->second->encoder, OPUS_SET_INBAND_FEC(enable ? 1 : 0)) == OPUS_OK;
}

static bool script_opus_encoder_set_dtx(int id, bool enable) {
	std::lock_guard<std::mutex> lock(g_opus_enc_map_mtx);
	auto it = g_opus_encoders.find(id);
	if (it == g_opus_encoders.end()) return false;
	std::lock_guard<std::mutex> inner(it->second->mtx);
	return opus_encoder_ctl(it->second->encoder, OPUS_SET_DTX(enable ? 1 : 0)) == OPUS_OK;
}

static bool script_opus_encoder_set_packet_loss(int id, int percentage) {
	if (percentage < 0 || percentage > 100) return false;
	std::lock_guard<std::mutex> lock(g_opus_enc_map_mtx);
	auto it = g_opus_encoders.find(id);
	if (it == g_opus_encoders.end()) return false;
	std::lock_guard<std::mutex> inner(it->second->mtx);
	return opus_encoder_ctl(it->second->encoder, OPUS_SET_PACKET_LOSS_PERC(percentage)) == OPUS_OK;
}

static bool script_opus_encoder_set_signal(int id, int signal_type) {
	std::lock_guard<std::mutex> lock(g_opus_enc_map_mtx);
	auto it = g_opus_encoders.find(id);
	if (it == g_opus_encoders.end()) return false;
	std::lock_guard<std::mutex> inner(it->second->mtx);
	// 0 = auto, 1 = voice, 2 = music
	int sig = OPUS_AUTO;
	if (signal_type == 1) sig = OPUS_SIGNAL_VOICE;
	else if (signal_type == 2) sig = OPUS_SIGNAL_MUSIC;
	return opus_encoder_ctl(it->second->encoder, OPUS_SET_SIGNAL(sig)) == OPUS_OK;
}

static bool script_opus_encoder_reset(int id) {
	std::lock_guard<std::mutex> lock(g_opus_enc_map_mtx);
	auto it = g_opus_encoders.find(id);
	if (it == g_opus_encoders.end()) return false;
	std::lock_guard<std::mutex> inner(it->second->mtx);
	it->second->input_buffer.clear();
	return opus_encoder_ctl(it->second->encoder, OPUS_RESET_STATE) == OPUS_OK;
}

// ---------------------------------------------------------------------------
// Decoder
// ---------------------------------------------------------------------------

// opus_decoder_create(sample_rate, channels, frame_ms = 20)
// Returns decoder ID (>0) on success, 0 on failure.
static int script_opus_decoder_create(int sample_rate, int channels, int frame_ms) {
	if (channels < 1 || channels > 2) return 0;
	if (sample_rate != 8000 && sample_rate != 12000 && sample_rate != 16000 && sample_rate != 24000 && sample_rate != 48000) return 0;
	int err = 0;
	OpusDecoder* dec = opus_decoder_create(sample_rate, channels, &err);
	if (err != OPUS_OK || !dec) return 0;
	int frame_size = sample_rate * frame_ms / 1000;
	auto st = std::make_unique<opus_dec_state>();
	st->decoder = dec;
	st->sample_rate = sample_rate;
	st->channels = channels;
	st->frame_size = frame_size;
	std::lock_guard<std::mutex> lock(g_opus_dec_map_mtx);
	int id = g_next_dec_id++;
	g_opus_decoders[id] = std::move(st);
	return id;
}

static bool script_opus_decoder_destroy(int id) {
	std::lock_guard<std::mutex> lock(g_opus_dec_map_mtx);
	auto it = g_opus_decoders.find(id);
	if (it == g_opus_decoders.end()) return false;
	{
		std::lock_guard<std::mutex> inner(it->second->mtx);
		opus_decoder_destroy(it->second->decoder);
	}
	g_opus_decoders.erase(it);
	return true;
}

// opus_decode(id, encoded_data) -- decode opus packets to PCM16 string.
// Input: length-prefixed opus packets. Output: raw PCM16 LE bytes.
static std::string script_opus_decode(int id, const std::string& encoded_data) {
	opus_dec_state* st = nullptr;
	{
		std::lock_guard<std::mutex> lock(g_opus_dec_map_mtx);
		auto it = g_opus_decoders.find(id);
		if (it == g_opus_decoders.end()) return "";
		st = it->second.get();
	}
	std::lock_guard<std::mutex> lock(st->mtx);
	const unsigned char* data = (const unsigned char*)encoded_data.data();
	int total = (int)encoded_data.size();
	// Decode to float first, then convert to int16
	std::vector<float> float_buf(st->frame_size * st->channels);
	std::string result;
	result.reserve(total * 4);
	int pos = 0;
	while (pos + 2 <= total) {
		unsigned short plen = *(const unsigned short*)(data + pos);
		pos += 2;
		if (pos + plen > total) break;
		int samples = opus_decode_float(st->decoder, data + pos, plen, float_buf.data(), st->frame_size, 0);
		pos += plen;
		if (samples > 0) {
			int count = samples * st->channels;
			for (int i = 0; i < count; i++) {
				float v = float_buf[i];
				if (v > 1.0f) v = 1.0f;
				if (v < -1.0f) v = -1.0f;
				opus_int16 s = (opus_int16)(v * 32767.0f);
				result.append((const char*)&s, sizeof(opus_int16));
			}
		}
	}
	return result;
}

// opus_decode_float(id, encoded_data, float[]@) -- decode directly to float array.
// Returns number of samples decoded (per channel).
static int script_opus_decode_float(int id, const std::string& encoded_data, CScriptArray* out_arr) {
	if (!out_arr) return 0;
	opus_dec_state* st = nullptr;
	{
		std::lock_guard<std::mutex> lock(g_opus_dec_map_mtx);
		auto it = g_opus_decoders.find(id);
		if (it == g_opus_decoders.end()) return 0;
		st = it->second.get();
	}
	std::lock_guard<std::mutex> lock(st->mtx);
	const unsigned char* data = (const unsigned char*)encoded_data.data();
	int total = (int)encoded_data.size();
	std::vector<float> float_buf(st->frame_size * st->channels);
	std::vector<float> all_samples;
	all_samples.reserve(st->frame_size * st->channels * 4);
	int total_frames = 0;
	int pos = 0;
	while (pos + 2 <= total) {
		unsigned short plen = *(const unsigned short*)(data + pos);
		pos += 2;
		if (pos + plen > total) break;
		int samples = opus_decode_float(st->decoder, data + pos, plen, float_buf.data(), st->frame_size, 0);
		pos += plen;
		if (samples > 0) {
			all_samples.insert(all_samples.end(), float_buf.begin(), float_buf.begin() + samples * st->channels);
			total_frames += samples;
		}
	}
	if (!all_samples.empty()) {
		out_arr->Resize((asUINT)all_samples.size());
		float* dest = (float*)out_arr->GetBuffer();
		if (dest) memcpy(dest, all_samples.data(), all_samples.size() * sizeof(float));
	}
	return total_frames;
}

static bool script_opus_decoder_reset(int id) {
	std::lock_guard<std::mutex> lock(g_opus_dec_map_mtx);
	auto it = g_opus_decoders.find(id);
	if (it == g_opus_decoders.end()) return false;
	std::lock_guard<std::mutex> inner(it->second->mtx);
	return opus_decoder_ctl(it->second->decoder, OPUS_RESET_STATE) == OPUS_OK;
}
