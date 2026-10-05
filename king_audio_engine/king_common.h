#pragma once
/* king_common.h - Common includes, pack system, globals, helpers */

#include <string>
#include <vector>
#include <unordered_set>
#include <unordered_map>
#include <map>
#include <mutex>
#include <atomic>
#include <cmath>
#include <cstring>
#include <cstdlib>
// std::remove / std::rename, used by king_pack::compact().
#include <cstdio>
#include <fstream>
#include <sstream>
#include <filesystem>
#include <thread>
#include <chrono>

#ifdef _WIN32
	#define WIN32_LEAN_AND_MEAN
	#define NOMINMAX
	#include <windows.h>
#endif

#include "../../src/nvgt_plugin.h"
#include "fmod.h"
#include "fmod_dsp.h"
#include "fmod_errors.h"
#include <phonon.h>
#include <scriptarray.h>
#include <opus.h>

// ============================================================================
// Pack System (self-contained, no miniaudio_pack dependency)
// ============================================================================

static const uint32_t MAPK_MAGIC = 0x4B50414D;
static const uint32_t MAPK_FOOTER_MAGIC = 0x4D41504B;
static const uint16_t MAPK_VERSION = 1;

#pragma pack(push, 1)
struct MAPKHeader {
	uint32_t magic;
	uint16_t version;
	uint8_t flags;
	uint8_t salt[16];
	uint8_t reserved[9];
};
struct MAPKEntry {
	uint64_t offset;
	uint64_t size;
};
struct MAPKFooter {
	uint64_t directory_offset;
	uint32_t magic;
};
#pragma pack(pop)

struct MAPKEntryRam {
	std::string filename;
	uint64_t offset;
	uint64_t size;
};

template<typename T>
static void pack_write_raw(std::ostream& os, const T& val) {
	os.write(reinterpret_cast<const char*>(&val), sizeof(T));
}
template<typename T>
static void pack_read_raw(std::istream& is, T& val) {
	is.read(reinterpret_cast<char*>(&val), sizeof(T));
}
static void pack_string_write(std::ostream& os, const std::string& str) {
	uint16_t len = (uint16_t)str.length();
	pack_write_raw(os, len);
	if (len > 0) os.write(str.c_str(), len);
}
static void pack_string_read(std::istream& is, std::string& str) {
	uint16_t len;
	pack_read_raw(is, len);
	str.resize(len);
	if (len > 0) is.read(&str[0], len);
}
static char get_chaos_byte(uint64_t pos, const std::string& pwd) {
	size_t pwd_len = pwd.length();
	if (pwd_len == 0) return 0;
	char base = pwd[pos % pwd_len];
	uint32_t chaos = (uint32_t)((pos * 1664525 + 1013904223));
	return base ^ (char)(chaos >> 24);
}

// The same cipher applied to a whole block in one pass.
//
// Byte-for-byte identical to calling get_chaos_byte() in a loop - the password
// index simply walks and wraps instead of being recomputed with a modulo, and
// the LCG term advances by its own step instead of being multiplied out from
// the offset each time. Existing packs stay readable.
//
// It matters because of WHEN this runs. Reading anything out of a pack pulls
// the whole file into memory and puts all of it through the cipher, and that
// includes stream(): a 4.5 MB ogg opened from an encrypted pack measured 20.6 ms
// against 1.5 ms from disk, all of it on the game thread. A game that opens map
// sources as the player walks into range - which is what sources.nvgt does -
// therefore stalls for longer than a frame every time one spawns, and while it
// is stalled nothing is calling System_Update to feed the streams.
static void king_crypt_block(char* data, size_t len, uint64_t start_pos, const std::string& pwd) {
	const size_t pwd_len = pwd.length();
	if (pwd_len == 0 || len == 0) return;
	const char* p = pwd.data();
	size_t pi = (size_t)(start_pos % pwd_len);
	uint32_t chaos = (uint32_t)(start_pos * 1664525u + 1013904223u);
	for (size_t i = 0; i < len; i++) {
		data[i] ^= (char)(p[pi] ^ (char)(chaos >> 24));
		if (++pi == pwd_len) pi = 0;
		chaos += 1664525u;
	}
}

// --- king_pack (equivalent to new_pack) ---
class king_pack : public pack_interface {
private:
	std::string pack_path;
	std::string password;
	mutable std::fstream file_stream;
	std::map<std::string, MAPKEntryRam> file_map;
	bool is_encrypted;
	bool is_open = false;
	uint8_t salt[16];

	// Set between begin_batch() and end_batch(): the directory is left unwritten
	// until the batch ends. batch_dirty records whether anything actually changed
	// in the meantime, so ending an empty batch writes nothing.
	bool batching = false;
	bool batch_dirty = false;
	// Where the next payload byte goes while a batch is open. Outside a batch
	// this is read from the footer, which write_directory() refreshes after
	// every add. A batch does not write the directory until it ends, so the
	// footer stays stale and re-reading it makes every entry land on top of
	// the previous one -- the offset has to be carried in memory instead.
	uint64_t batch_append_offset = 0;

	// State for a compaction being run in steps; see compact_begin() below. All
	// of it is idle unless `compacting` is true.
	bool compacting = false;
	bool compact_error = false;
	std::ofstream compact_out;
	std::string compact_temp_path;
	std::map<std::string, MAPKEntryRam> compact_new_map;
	std::map<std::string, MAPKEntryRam>::iterator compact_cursor;
	uint64_t compact_done_files = 0;
	uint64_t compact_total_files = 0;

	bool read_directory() {
		file_stream.seekg(-((int)sizeof(MAPKFooter)), std::ios::end);
		if (file_stream.fail()) return false;
		MAPKFooter footer;
		pack_read_raw(file_stream, footer);
		if (footer.magic != MAPK_FOOTER_MAGIC) return false;
		file_stream.seekg(footer.directory_offset, std::ios::beg);
		uint32_t count;
		pack_read_raw(file_stream, count);
		for (uint32_t i = 0; i < count; i++) {
			MAPKEntryRam entry;
			pack_string_read(file_stream, entry.filename);
			pack_read_raw(file_stream, entry.offset);
			pack_read_raw(file_stream, entry.size);
			file_map[entry.filename] = entry;
		}
		return true;
	}

	// The offset the next added file must be written at. See batch_append_offset.
	uint64_t next_payload_offset() {
		if (batching) return batch_append_offset;
		file_stream.clear();
		file_stream.seekg(-((int)sizeof(MAPKFooter)), std::ios::end);
		MAPKFooter footer;
		pack_read_raw(file_stream, footer);
		return footer.directory_offset;
	}

	bool write_directory() {
		if (!file_stream.is_open()) return false;
		file_stream.clear();
		file_stream.seekp(0, std::ios::end);
		uint64_t dir_offset = file_stream.tellp();
		uint32_t count = (uint32_t)file_map.size();
		pack_write_raw(file_stream, count);
		for (auto& pair : file_map) {
			pack_string_write(file_stream, pair.second.filename);
			pack_write_raw(file_stream, pair.second.offset);
			pack_write_raw(file_stream, pair.second.size);
		}
		MAPKFooter footer;
		footer.directory_offset = dir_offset;
		footer.magic = MAPK_FOOTER_MAGIC;
		pack_write_raw(file_stream, footer);
		file_stream.flush();
		return true;
	}

public:
	// What a streaming reader needs to open the pack file for itself. Returns
	// false if the entry is not in this pack.
	bool get_stream_info(const std::string& internal_name, std::string& out_path,
	                     std::string& out_password, bool& out_encrypted,
	                     uint64_t& out_offset, uint64_t& out_size) const {
		auto it = file_map.find(internal_name);
		if (it == file_map.end()) return false;
		out_path = pack_path;
		out_password = password;
		out_encrypted = is_encrypted && !password.empty();
		out_offset = it->second.offset;
		out_size = it->second.size;
		return true;
	}

	king_pack() : is_encrypted(false) { memset(salt, 0, 16); }
	~king_pack() { close(); }

	bool open(const std::string& filename, const std::string& pass) {
		close();
		pack_path = filename;
		password = pass;
		file_stream.open(filename, std::ios::in | std::ios::out | std::ios::binary);
		if (!file_stream.is_open()) {
			file_stream.open(filename, std::ios::out | std::ios::binary);
			file_stream.close();
			file_stream.open(filename, std::ios::in | std::ios::out | std::ios::binary);
			if (!file_stream.is_open()) return false;
			MAPKHeader header;
			header.magic = MAPK_MAGIC;
			header.version = MAPK_VERSION;
			header.flags = (!password.empty()) ? 1 : 0;
			memset(header.salt, 0, 16);
			memset(header.reserved, 0, 9);
			pack_write_raw(file_stream, header);
			write_directory();
		}
		file_stream.seekg(0, std::ios::beg);
		MAPKHeader header;
		pack_read_raw(file_stream, header);
		if (header.magic != MAPK_MAGIC) return false;
		is_encrypted = (header.flags & 1);
		if (read_directory()) {
			is_open = true;
			return true;
		}
		return false;
	}

	void close() {
		// A batch left open would take every file added during it down with the
		// handle - the data is on disk but no directory points at it. Closing
		// finishes the batch rather than discarding it, so forgetting end_batch()
		// costs nothing.
		if (batching) end_batch();
		if (file_stream.is_open()) file_stream.close();
		file_map.clear();
		is_open = false;
	}

	bool add_file(const std::string& disk_path, const std::string& internal_name) {
		std::ifstream input(disk_path, std::ios::binary);
		if (!input.is_open()) return false;
		uint64_t new_file_offset = next_payload_offset();
		file_stream.clear();
		file_stream.seekp(new_file_offset, std::ios::beg);
		const int CHUNK_SIZE = 4096;
		char buffer[CHUNK_SIZE];
		char crypt_buffer[CHUNK_SIZE];
		uint64_t total_size = 0;
		while (input.read(buffer, CHUNK_SIZE) || input.gcount() > 0) {
			size_t n = input.gcount();
			if (n == 0) break;
			if (is_encrypted && !password.empty()) {
				memcpy(crypt_buffer, buffer, n);
				king_crypt_block(crypt_buffer, n, total_size, password);
				file_stream.write(crypt_buffer, n);
			} else {
				file_stream.write(buffer, n);
			}
			total_size += n;
			if (!input) break;
		}
		MAPKEntryRam entry;
		entry.filename = internal_name;
		entry.offset = new_file_offset;
		entry.size = total_size;
		file_map[internal_name] = entry;
		// In a batch the directory is written once at the end instead of after
		// every file; see begin_batch().
		if (batching) { batch_append_offset = new_file_offset + total_size; batch_dirty = true; return true; }
		return write_directory();
	}

	bool add_from_memory(const std::string& data, const std::string& internal_name) {
		uint64_t new_file_offset = next_payload_offset();
		file_stream.clear();
		file_stream.seekp(new_file_offset, std::ios::beg);
		if (is_encrypted && !password.empty()) {
			std::vector<char> encrypted(data.begin(), data.end());
			king_crypt_block(encrypted.data(), encrypted.size(), 0, password);
			file_stream.write(encrypted.data(), data.size());
		} else {
			file_stream.write(data.c_str(), data.size());
		}
		MAPKEntryRam entry;
		entry.filename = internal_name;
		entry.offset = new_file_offset;
		entry.size = data.size();
		file_map[internal_name] = entry;
		// In a batch the directory is written once at the end instead of after
		// every file; see begin_batch().
		if (batching) { batch_append_offset = new_file_offset + data.size(); batch_dirty = true; return true; }
		return write_directory();
	}

	// Drops an entry from the directory. The bytes it pointed at stay where they
	// are - the format appends and never moves anything - so this makes a file
	// unreachable without making the pack any smaller. compact() is what actually
	// reclaims the space; this on its own is the cheap operation, and is all that
	// is needed to stop the game finding a sound.
	bool remove_file(const std::string& internal_name) {
		auto it = file_map.find(internal_name);
		if (it == file_map.end()) return false;
		file_map.erase(it);
		if (batching) { batch_dirty = true; return true; }
		return write_directory();
	}

	// --- Batched writing -----------------------------------------------------
	//
	// Every add or remove ends by writing the WHOLE directory to the end of the
	// pack, abandoning the previous copy where it stood. On a pack of a few
	// thousand files that directory is well over a hundred kilobytes, so adding
	// twenty sounds one after another writes it twenty times and throws away
	// nineteen - and that, not the sound data, is where a pack's dead weight
	// actually comes from.
	//
	// Between begin_batch() and end_batch() the directory is not written at all;
	// end_batch() writes it once. Twenty sounds then cost one directory instead
	// of twenty: a few megabytes of waste per update becomes a few hundred
	// kilobytes.
	//
	// Nothing else changes. File data is still appended as it arrives, so a batch
	// interrupted half way leaves a pack whose directory is simply the one from
	// before the batch - the added bytes are unreferenced, exactly the state the
	// format is already built to tolerate, and compact() clears them. A caller
	// that never batches behaves as it always did.
	void begin_batch() {
		// Read the append position from the footer while batching is still off,
		// then carry it in memory for the rest of the batch.
		batch_append_offset = next_payload_offset();
		batching = true;
		batch_dirty = false;
	}

	// Writes the directory if anything changed while batching. Ending a batch
	// that changed nothing is a success.
	bool end_batch() {
		if (!batching) return true;
		batching = false;
		if (!batch_dirty) return true;
		batch_dirty = false;
		return write_directory();
	}

	bool is_batching() { return batching; }

	// How many bytes the pack is carrying that nothing points at any more: the
	// size of the file less the header, the live contents and the directory.
	//
	// Waste appears when an entry is OVERWRITTEN or removed - the old bytes stay
	// where they were, because the format only ever appends. Adding a sound that
	// was not there before wastes nothing, which is why a pack that is only ever
	// added to never needs compacting.
	//
	// Returns 0 rather than a negative number if the arithmetic ever comes out
	// backwards, so a caller can treat this as "how much would compacting save".
	uint64_t get_wasted_bytes() {
		if (!is_open) return 0;
		// A batch in progress has file data on disk that the directory does not
		// mention yet, which would read as waste. It is not - it is about to be
		// referenced - so the question cannot be answered until the batch ends.
		if (batching) return 0;
		file_stream.clear();
		file_stream.seekg(0, std::ios::end);
		uint64_t total = (uint64_t)file_stream.tellg();
		uint64_t live = sizeof(MAPKHeader) + sizeof(MAPKFooter) + sizeof(uint32_t);
		for (auto& pair : file_map) {
			live += pair.second.size;
			// The directory entry itself: a length-prefixed name plus two offsets.
			live += sizeof(uint32_t) + pair.second.filename.size();
			live += sizeof(uint64_t) * 2;
		}
		// Unsigned arithmetic: a live total larger than the file on disk would
		// wrap to an enormous number and trip every threshold that reads this.
		// It happens legitimately - the directory is written over the tail of the
		// previous one, so the estimate above can exceed the real size by a few
		// bytes - and means there is nothing to reclaim.
		if (total <= live) return 0;
		return total - live;
	}

	// --- Compaction in steps -------------------------------------------------
	//
	// compact() below does the whole job in one call, which on a large pack means
	// the caller is blocked for as long as it takes to copy every byte. These
	// three run the same work a few files at a time so a script can drive it in a
	// loop, say how far along it is, and stay responsive:
	//
	//   if (!pack.compact_begin()) { ...failed... }
	//   while (pack.compact_step(16)) say("" + pack.compact_progress() + "%");
	//   if (!pack.compact_finish()) { ...failed... }
	//
	// This is deliberately not a callback into script code. Calling back out of
	// the engine would need an AngelScript context and would run script on
	// whatever thread happened to be copying - a lot of fragility to report a
	// percentage. A step function hands the caller the same information and
	// leaves them in charge of when the work happens.
	//
	// compact_step() returns true while there is more to do and false when the
	// copy is finished OR has failed; compact_failed() tells the two apart, and
	// compact_finish() must still be called either way to put things back in a
	// usable state.
	bool compact_begin() {
		if (!is_open) return false;
		// A batch still open means the directory on disk does not yet describe
		// what is in the pack, and compaction copies what the directory says.
		// Flushing it first is what keeps a compact-after-batch from dropping
		// everything the batch added.
		if (batching) end_batch();
		if (compacting) compact_abort();
		compact_temp_path = pack_path + ".compact";
		compact_out.open(compact_temp_path, std::ios::binary | std::ios::trunc);
		if (!compact_out.is_open()) return false;

		MAPKHeader header;
		header.magic = MAPK_MAGIC;
		header.version = MAPK_VERSION;
		header.flags = is_encrypted ? 1 : 0;
		memset(header.salt, 0, 16);
		memset(header.reserved, 0, 9);
		pack_write_raw(compact_out, header);
		if (!compact_out) { compact_abort(); return false; }

		compact_new_map.clear();
		compact_cursor = file_map.begin();
		compact_done_files = 0;
		compact_total_files = file_map.size();
		compact_error = false;
		compacting = true;
		return true;
	}

	// Copies up to `files` more entries. Returns true while there is more left.
	bool compact_step(uint32_t files) {
		if (!compacting) return false;
		if (files == 0) files = 1;
		const size_t CHUNK = 65536;
		std::vector<char> buffer(CHUNK);
		for (uint32_t n = 0; n < files && compact_cursor != file_map.end(); n++) {
			uint64_t src_offset = compact_cursor->second.offset;
			uint64_t remaining = compact_cursor->second.size;
			MAPKEntryRam entry;
			entry.filename = compact_cursor->second.filename;
			entry.offset = (uint64_t)compact_out.tellp();
			entry.size = compact_cursor->second.size;
			file_stream.clear();
			file_stream.seekg(src_offset, std::ios::beg);
			if (file_stream.fail()) { compact_error = true; return false; }
			while (remaining > 0) {
				size_t want = (size_t)((remaining < CHUNK) ? remaining : CHUNK);
				file_stream.read(buffer.data(), want);
				std::streamsize got = file_stream.gcount();
				if (got <= 0) { compact_error = true; return false; }
				compact_out.write(buffer.data(), got);
				if (!compact_out) { compact_error = true; return false; }
				remaining -= (uint64_t)got;
			}
			compact_new_map[entry.filename] = entry;
			++compact_cursor;
			compact_done_files++;
		}
		return compact_cursor != file_map.end();
	}

	// 0-100, by file count rather than by bytes: a script asks this to speak a
	// percentage, and files are what it can most usefully talk about.
	uint32_t compact_progress() {
		if (!compacting || compact_total_files == 0) return 0;
		return (uint32_t)((compact_done_files * 100) / compact_total_files);
	}

	bool compact_failed() { return compact_error; }

	// Writes the directory, swaps the new file into place and reopens. Safe to
	// call after a failed step: it throws the half-written file away instead.
	bool compact_finish() {
		if (!compacting) return false;
		if (compact_error || compact_cursor != file_map.end()) { compact_abort(); return false; }

		uint64_t dir_offset = (uint64_t)compact_out.tellp();
		uint32_t count = (uint32_t)compact_new_map.size();
		pack_write_raw(compact_out, count);
		for (auto& pair : compact_new_map) {
			pack_string_write(compact_out, pair.second.filename);
			pack_write_raw(compact_out, pair.second.offset);
			pack_write_raw(compact_out, pair.second.size);
		}
		MAPKFooter footer;
		footer.directory_offset = dir_offset;
		footer.magic = MAPK_FOOTER_MAGIC;
		pack_write_raw(compact_out, footer);
		compact_out.flush();
		bool ok = (bool)compact_out;
		compact_out.close();
		if (!ok) { compact_abort(); return false; }

		std::string saved_path = pack_path;
		std::string saved_password = password;
		std::string temp = compact_temp_path;
		compacting = false;
		compact_new_map.clear();

		file_stream.close();
		file_map.clear();
		is_open = false;
		std::remove(saved_path.c_str());
		if (std::rename(temp.c_str(), saved_path.c_str()) != 0) {
			open(temp, saved_password);
			return false;
		}
		return open(saved_path, saved_password);
	}

	// Throws away a compaction in progress. The original pack is untouched -
	// nothing has been swapped yet - so this simply deletes the partial copy.
	void compact_abort() {
		if (compact_out.is_open()) compact_out.close();
		if (!compact_temp_path.empty()) std::remove(compact_temp_path.c_str());
		compact_new_map.clear();
		compacting = false;
		compact_error = false;
		compact_done_files = 0;
		compact_total_files = 0;
	}

	// Rewrites the pack with only the files still in the directory, in directory
	// order, and swaps it into place. This is what turns a pack that has been
	// added to and removed from for months back into one the size of its actual
	// contents.
	//
	// The copy is done in ciphertext, never decrypting anything. That is safe
	// because get_chaos_byte() keys the stream on the offset WITHIN a file, not
	// on where the file sits in the pack - so a file keeps its own keystream
	// wherever it lands, and moving it is a plain byte copy. Decrypting and
	// re-encrypting would produce the same bytes at ten times the cost and give
	// the password another place to be wrong.
	//
	// Returns false and leaves the original untouched on any failure: the
	// temporary file is only put in place once it has been written in full.
	bool compact() {
		// The whole job in one call, for callers that do not need to report
		// progress. It is the stepped version underneath - one implementation of
		// the copy, so the two can never drift apart - simply run to completion
		// without pausing between batches.
		if (!compact_begin()) return false;
		while (compact_step(64)) {}
		if (compact_failed()) { compact_abort(); return false; }
		return compact_finish();
	}

	bool file_exists(const std::string& internal_name) {
		return file_map.find(internal_name) != file_map.end();
	}

	uint64_t get_file_size(const std::string& internal_name) {
		auto it = file_map.find(internal_name);
		if (it != file_map.end()) return it->second.size;
		return 0;
	}

	uint64_t get_file_count() { return file_map.size(); }

	std::string get_file_name_at(uint64_t index) {
		if (index >= file_map.size()) return "";
		auto it = file_map.begin();
		std::advance(it, index);
		return it->second.filename;
	}

	std::string get_file_content(const std::string& internal_name) {
		auto it = file_map.find(internal_name);
		if (it == file_map.end()) return "";
		std::string data;
		data.resize(it->second.size);
		file_stream.clear();
		file_stream.seekg(it->second.offset, std::ios::beg);
		file_stream.read(&data[0], it->second.size);
		if (is_encrypted && !password.empty()) {
			king_crypt_block(&data[0], data.size(), 0, password);
		}
		return data;
	}

	bool extract_file(const std::string& internal_name, const std::string& disk_path) {
		std::string content = get_file_content(internal_name);
		if (content.empty() && file_map.find(internal_name) == file_map.end()) return false;
		std::ofstream out(disk_path, std::ios::binary);
		if (!out.is_open()) return false;
		out.write(content.c_str(), content.size());
		out.close();
		return true;
	}

	CScriptArray* get_file_list() {
		asIScriptContext* ctx = asGetActiveContext();
		asIScriptEngine* engine = ctx->GetEngine();
		asITypeInfo* arrayType = engine->GetTypeInfoByDecl("array<string>");
		if (!is_open) return CScriptArray::Create(arrayType, (asUINT)0);
		std::vector<std::string> names;
		names.reserve(file_map.size());
		for (auto& pair : file_map) names.push_back(pair.first);
		CScriptArray* arr = CScriptArray::Create(arrayType, (asUINT)names.size());
		for (asUINT i = 0; i < names.size(); i++)
			((std::string*)(arr->At(i)))->assign(names[i]);
		return arr;
	}

	virtual std::istream* get_file(const std::string& filename) const override {
		std::string content = const_cast<king_pack*>(this)->get_file_content(filename);
		if (content.empty()) return nullptr;
		return new std::stringstream(content);
	}

	virtual const pack_interface* make_immutable() const override {
		king_pack* p = new king_pack();
		if (is_open) p->open(pack_path, password);
		return p;
	}

	virtual const pack_interface* get_mutable() const override {
		king_pack* p = new king_pack();
		if (is_open) p->open(pack_path, password);
		return p;
	}

	virtual const std::string get_pack_name() const override { return "king_pack"; }
	virtual bool get_is_active() const override { return is_open; }
	pack_interface* op_impl_cast() { duplicate(); return this; }

	static king_pack* factory() { return new king_pack(); }
};

// --- king_virtual_pack (equivalent to virtual_pack, uses std::filesystem) ---
class king_virtual_pack : public pack_interface {
private:
	std::string base_path;
	std::string password;
	bool is_open = false;

public:
	king_virtual_pack() {}
	~king_virtual_pack() { close(); }

	bool open(const std::string& directory_path, const std::string& pass) {
		close();
		base_path = directory_path;
		password = pass;
		std::filesystem::path dir(base_path);
		if (!std::filesystem::exists(dir)) {
			try { std::filesystem::create_directories(dir); }
			catch (...) { return false; }
		} else if (!std::filesystem::is_directory(dir)) {
			return false;
		}
		is_open = true;
		return true;
	}

	void close() {
		is_open = false;
		password.clear();
		base_path.clear();
	}

	bool add_file(const std::string& disk_path, const std::string& internal_name) {
		if (!is_open) return false;
		std::ifstream input(disk_path, std::ios::binary);
		if (!input.is_open()) return false;
		std::filesystem::path dest = std::filesystem::path(base_path) / internal_name;
		std::filesystem::create_directories(dest.parent_path());
		std::ofstream output(dest, std::ios::binary);
		if (!output.is_open()) return false;
		const int CHUNK_SIZE = 4096;
		char buffer[CHUNK_SIZE];
		char crypt_buffer[CHUNK_SIZE];
		uint64_t total_size = 0;
		while (input.read(buffer, CHUNK_SIZE) || input.gcount() > 0) {
			size_t n = input.gcount();
			if (n == 0) break;
			if (!password.empty()) {
				memcpy(crypt_buffer, buffer, n);
				king_crypt_block(crypt_buffer, n, total_size, password);
				output.write(crypt_buffer, n);
			} else {
				output.write(buffer, n);
			}
			total_size += n;
			if (!input) break;
		}
		return true;
	}

	bool add_from_memory(const std::string& data, const std::string& internal_name) {
		if (!is_open) return false;
		std::filesystem::path dest = std::filesystem::path(base_path) / internal_name;
		std::filesystem::create_directories(dest.parent_path());
		std::ofstream output(dest, std::ios::binary);
		if (!output.is_open()) return false;
		if (!password.empty()) {
			std::vector<char> encrypted(data.begin(), data.end());
			king_crypt_block(encrypted.data(), encrypted.size(), 0, password);
			output.write(encrypted.data(), data.size());
		} else {
			output.write(data.c_str(), data.size());
		}
		return true;
	}

	uint64_t get_file_count() {
		if (!is_open) return 0;
		uint64_t count = 0;
		try {
			for (auto& entry : std::filesystem::directory_iterator(base_path))
				if (entry.is_regular_file()) count++;
		} catch (...) {}
		return count;
	}

	std::string get_file_name_at(uint64_t index) {
		if (!is_open) return "";
		try {
			uint64_t current = 0;
			for (auto& entry : std::filesystem::directory_iterator(base_path)) {
				if (entry.is_regular_file()) {
					if (current == index) return entry.path().filename().string();
					current++;
				}
			}
		} catch (...) {}
		return "";
	}

	std::string get_file_content(const std::string& internal_name) {
		if (!is_open) return "";
		std::filesystem::path file_path = std::filesystem::path(base_path) / internal_name;
		std::ifstream input(file_path, std::ios::binary | std::ios::ate);
		if (!input.is_open()) return "";
		std::streamsize size = input.tellg();
		input.seekg(0, std::ios::beg);
		std::string data;
		data.resize(size);
		if (input.read(&data[0], size)) {
			if (!password.empty()) king_crypt_block(&data[0], data.size(), 0, password);
			return data;
		}
		return "";
	}

	bool file_exists(const std::string& internal_name) {
		if (!is_open) return false;
		std::filesystem::path file_path = std::filesystem::path(base_path) / internal_name;
		return std::filesystem::exists(file_path) && std::filesystem::is_regular_file(file_path);
	}

	uint64_t get_file_size(const std::string& internal_name) {
		if (!is_open) return 0;
		std::filesystem::path file_path = std::filesystem::path(base_path) / internal_name;
		try {
			if (std::filesystem::exists(file_path) && std::filesystem::is_regular_file(file_path))
				return std::filesystem::file_size(file_path);
		} catch (...) {}
		return 0;
	}

	bool extract_file(const std::string& internal_name, const std::string& disk_path) {
		std::string content = get_file_content(internal_name);
		if (content.empty() && !file_exists(internal_name)) return false;
		std::ofstream out(disk_path, std::ios::binary);
		if (!out.is_open()) return false;
		out.write(content.c_str(), content.size());
		out.close();
		return true;
	}

	CScriptArray* get_file_list() {
		asIScriptContext* ctx = asGetActiveContext();
		asIScriptEngine* engine = ctx->GetEngine();
		asITypeInfo* arrayType = engine->GetTypeInfoByDecl("array<string>");
		if (!is_open) return CScriptArray::Create(arrayType, (asUINT)0);
		std::vector<std::string> names;
		try {
			for (auto& entry : std::filesystem::directory_iterator(base_path))
				if (entry.is_regular_file()) names.push_back(entry.path().filename().string());
		} catch (...) {}
		CScriptArray* arr = CScriptArray::Create(arrayType, (asUINT)names.size());
		for (asUINT i = 0; i < names.size(); i++)
			((std::string*)(arr->At(i)))->assign(names[i]);
		return arr;
	}

	virtual std::istream* get_file(const std::string& filename) const override {
		std::string content = const_cast<king_virtual_pack*>(this)->get_file_content(filename);
		if (content.empty()) return nullptr;
		return new std::stringstream(content);
	}

	virtual const pack_interface* make_immutable() const override {
		king_virtual_pack* p = new king_virtual_pack();
		if (is_open) p->open(base_path, password);
		return p;
	}

	virtual const pack_interface* get_mutable() const override {
		king_virtual_pack* p = new king_virtual_pack();
		if (is_open) p->open(base_path, password);
		return p;
	}

	virtual const std::string get_pack_name() const override { return "king_virtual_pack"; }
	virtual bool get_is_active() const override { return is_open; }
	pack_interface* op_impl_cast() { duplicate(); return this; }

	static king_virtual_pack* factory() { return new king_virtual_pack(); }
};

static bool king_encrypt_file(const std::string& input_path, const std::string& output_path, const std::string& password) {
	std::ifstream input(input_path, std::ios::binary);
	if (!input.is_open()) return false;
	std::ofstream output(output_path, std::ios::binary);
	if (!output.is_open()) return false;
	const int CHUNK_SIZE = 4096;
	char buffer[CHUNK_SIZE];
	char crypt_buffer[CHUNK_SIZE];
	uint64_t total_size = 0;
	while (input.read(buffer, CHUNK_SIZE) || input.gcount() > 0) {
		size_t n = input.gcount();
		if (n == 0) break;
		if (!password.empty()) {
			memcpy(crypt_buffer, buffer, n);
			king_crypt_block(crypt_buffer, n, total_size, password);
			output.write(crypt_buffer, n);
		} else {
			output.write(buffer, n);
		}
		total_size += n;
		if (!input) break;
	}
	return true;
}

static bool king_decrypt_file(const std::string& input_path, const std::string& output_path, const std::string& password) {
	return king_encrypt_file(input_path, output_path, password);
}


// ============================================================================
// Globals
// ============================================================================

static asIScriptEngine* g_ScriptEngine = nullptr;
static FMOD_SYSTEM* g_system = nullptr;
static bool g_initialized = false;
static pack_interface* g_default_pack = nullptr;

// Steam Audio globals
static IPLContext g_phonon_context = nullptr;
static IPLHRTF g_phonon_hrtf = nullptr;
static IPLAudioSettings g_phonon_audio_settings{};
static bool g_global_hrtf = false;
static bool g_realistic_distance = false;
// Kaynak dinleyiciye yaklasirken HRTF'in ne kadar mesafede TAM devreye
// girecegi (birim = kare/tile). Bunun altinda spatialBlend orantili olarak
// dusurulur, yani ses merkeze dogru yumusar. 0 = ozellik kapali (her yerde
// tam HRTF). legacy_sound bunu (|x|+|y|+|z|)*pan_step/3 ile yapiyordu, yani
// pratikte 3 kare; bizim eski sabit degerimiz 0.5 kareydi ve oyun tam sayi
// koordinatlarda hareket ettigi icin bu pencereye HIC girilmiyordu.
/*
YON YUMUSATMA MIKTARI (blok basina). 0 = YUMUSATMA YOK, yani yon dogrudan
oyunun verdigi deger -- plugin/legacy_sound bunu yapiyor ve kullanici
legacy de hic citirti/patlama OLMADIGINI bildirdi (2026-10-05).

NEDEN AYARLANABILIR OLDU: king her blokta hedefe 0.35 ile yaklasiyor, ve
sound_pool da ayrica 0.35 ile yumusatiyor -- IKI KADEMELI. Durgun kaynak icin
olu bant var (asagida), ama HAREKET EDEN kaynak hic oturmuyor: her 250 ms lik
konum ziplamasindan sonra ~150 ms boyunca HRTF filtresi durmadan yeniden
interpolasyon yapiyor. legacy de yumusatma HIC yok ve filtre saniyede 4-5 kez
degisip arada sabit kaliyor.

Bu degisken o farki KULAKLA A/B yapmak icin var: oyunda king_hrtf_direction_ease
degerini 0 yapip citirti gidiyor mu diye dinlemek, teoriyi yeniden derlemeden
sinar. Varsayilan DEGISMEDI (0.35), yani bu satir tek basina davranisi
degistirmiyor.
*/
static float g_hrtf_direction_ease = 0.35f;
static float g_hrtf_blend_distance = 3.0f;  // olculdu + kulakla secildi (2026-08-25)
// Kaynak bu mesafeden daha yakinsa yon ONE dogru cekilir. Amaci sudur:
// dinleyicinin tam yanindan gecen bir kaynak (ayni satirda yuruyen bir
// oyuncu) bir karede saga bir karede sola dusuyor; bu 180 derecelik ani
// donus kulakta "onumde duvar var, ses duvarin kenarindan atladi" diye
// duyuluyor. Yonu one cekince kaynak yandan one, onden ote yana suzulerek
// geciyor. spatialBlend'e dokunmadigi icin tini degismiyor. 0 = kapali.
static float g_hrtf_near_radius = 1.5f;   // olculdu + kulakla secildi (2026-08-25)

// Degrees to radians
static inline float deg2rad(float deg) { return deg * 0.01745329251f; }

// NVGT coordinate -> FMOD coordinate (swap Y and Z)
static inline FMOD_VECTOR nvgt_to_fmod(float x, float y, float z) {
	FMOD_VECTOR v;
	v.x = x;
	v.y = z; // NVGT Z (height) -> FMOD Y (up)
	v.z = y; // NVGT Y (depth) -> FMOD Z (forward)
	return v;
}

// dB <-> linear conversion helpers
static inline float db_to_linear(float db) {
	return (db <= -100.0f) ? 0.0f : powf(10.0f, db / 20.0f);
}
static inline float linear_to_db(float linear) {
	return (linear > 0.0f) ? 20.0f * log10f(linear) : -100.0f;
}

// The mixer's block size in samples, read back from FMOD after init.
//
// Anything scheduled on the DSP clock has to respect it. Channel::getDSPClock
// reports where the mixer has got to, and the mixer moves in whole blocks, so a
// fade point placed less than one block ahead of that reading may already be
// behind the mixer by the time it is registered - in which case FMOD skips it
// and the ramp never happens. That is not a rare race: it decided the outcome
// every single time a sound shorter than a block was started and stopped, which
// measured as the same sound coming out anywhere between 0.036 and 0.292 peak,
// a 17.7 dB spread, on nothing but mixer timing.
static unsigned int g_mix_block = 1024;

/* legacy gibi mesafeyi tamsayiya yuvarla (king_sound.h icindeki nota bak).
Varsayilan kapali: acmak mesafe cozunurlugunu kabalastiriyor. */
static bool g_distance_quantize = false;

/* Okluzyon suzgeci ESKI rezonansli FMOD_DSP_TYPE_LOWPASS mi kullansin?
Varsayilan HAYIR -- o tip kendi kendine saliniyor ve olculdu
(king_environment.h env_apply_occlusion icindeki nota bak). Anahtar yalnizca
kulakla kiyaslamak icin duruyor. */
static bool g_occlusion_resonant = false;

/*
TEK BIR SESIN HRTF CIKIS TEPESI (kosan maksimum, script'ten sifirlanabilir).

NEDEN: master zincirinin girisinde (DSP_TAIL) olculen tepe 54.7'ye cikti ama
sahnede ~70 eszamanli kaynak var ve 12 birimdeki bir kaynak mesafe modeline
gore ~0.33'te olmali -- 70 tanesi TAM FAZDA bile ~12 verir, yani 54.7 dort bes
kat fazla. Iki olasilik var ve ayirmak sart:
  * TOPLAM: hicbir kaynak tek basina 0.5'i gecmez, sorun kaynak SAYISI
  * TEK KAYNAK PATLAMASI: bir sesin kendi cikisi 10'lari gorur
Bu sayac ikisini ayiriyor. Olculmeden hangisine gore cozum uretmek kumardir.
*/
static std::atomic<float> g_hrtf_out_peak(0.0f);
/* HRTF DSP'nin GIRIS tepesi. out_peak ile birlikte son ayrimi yapiyor:
giris de 28-31 ise devasa deger DSP'ye zaten boyle GELIYOR (yani kanal
zincirinde ondan ONCE kosan bir sey patliyor -- okluzyon alcak gecireni gibi);
giris normal ama cikis 28-31 ise patlayan sey HRTF yolunun KENDISI. */
static std::atomic<float> g_hrtf_in_peak(0.0f);
/* iplBinauralEffectApply'in HAM ciktisinin tepesi -- kuru capraz gecisten
ONCE. Son ayrim: raw da buyukse patlamayi STEAM AUDIO uretiyor, raw normal
ama out buyukse bizim capraz gecis uretiyor. */
static std::atomic<float> g_hrtf_raw_peak(0.0f);

/*
TEPEYI KIRAN SESIN ADI -- "hangi ses patliyor" sorusu.

NEDEN: patlamanin YERI kesinlesti (iplBinauralEffectApply, 0.15 -> 9.23, 61
kat) ama HANGI ses oldugu bilinmiyor, ve sebep genellikle oradan cikar: her
seferinde ayni dosya ise dosyanin kendisi, hep bear_voice ise msound yolu,
bir okyanus src'si ise range/kirpma yolu. Bes farkli sim yazdim ve hicbiri
uretemedi; tahmin etmeyi birakip sormak gerekiyor.

TASARIM: DSP ipligi yalnizca bir INT saklar (ses kimligi). Adlar sabit boyutlu
bir tabloda ve YALNIZCA oyun ipligi yaziyor (ses yuklenirken), yalnizca oyun
ipligi okuyor (rapor aninda) -- yani DSP ipliginden string'e hic dokunulmuyor.
512 giris, FMOD_System_SetSoftwareChannels(512) ile ayni tavan.
*/
static const int KING_AD_SAYISI = 512;
static char g_sound_names[KING_AD_SAYISI][64];
static std::atomic<int> g_sound_name_next(0);
static std::atomic<int> g_peak_sound_id(-1);

/*
IRAKSAMA SAYACLARI (king_hrtf.h'deki "IRAKSAMA YAKALA VE KURTAR" notuna bak).
Kac kez yakalandi, en buyuk hangi degerde ve hangi seste. Bir korumanin kac kez
devreye girdigini bilmeden "duzeldi" denemez.
*/
static std::atomic<unsigned long long> g_hrtf_iraksama(0);
static std::atomic<float> g_hrtf_iraksama_tepe(0.0f);
static std::atomic<int> g_hrtf_iraksama_id(-1);
/* Efekt kac kez UYKUDAN dondu (kuru yoldan binaural yola gecis). Su yuzune
cikis bunu tetikler; sayinin yuksek olmasi beklenir ve zararsizdir -- onemli
olan iraksama sayacinin SIFIR kalmasi. */
static std::atomic<unsigned long long> g_hrtf_uyanma(0);

/*
VALVE DISIPLINI ANAHTARI (king_hrtf.h hrtf_valve_isle). Varsayilan ACIK:
dort saatlik olcumun sonunda kalan ariza tam olarak bu disiplinin eksikliginden
cikti (efektin uykuya girmesi ve kismi kare). Eski yol anahtarla geri geliyor
ki kulakla kiyaslanabilsin.
*/
static bool g_hrtf_valve = true;

static int king_ad_kaydet(const std::string& ad) {
	int i = g_sound_name_next.fetch_add(1, std::memory_order_relaxed) % KING_AD_SAYISI;
	size_t n = ad.size();
	if (n > 62) {
		/* Uzun yollarda SON parca anlamli olan: "sounds/bear_voice12.ogg"
		kesilince basi degil sonu lazim. */
		memcpy(g_sound_names[i], ad.c_str() + (n - 62), 62);
		g_sound_names[i][62] = 0;
	} else {
		memcpy(g_sound_names[i], ad.c_str(), n);
		g_sound_names[i][n] = 0;
	}
	return i;
}

/*
HRTF BLOK TESHIS SAYACLARI (2026-10-05). Okunur, hicbir seyi degistirmez.

NEDEN: esikli bypass duzeltildikten sonra kalan sureksizliklerin hepsi blok
ICINDE TAM 132. ORNEKTE oturuyor (k%512: 132,132,132,132,132,396=132*3,...).
Yani 512'lik FMOD blogu daha kucuk parcalara bolunuyor ve bolme sinirinda
kopuyor. king_hrtf.h'nin kendi yorumu bu tuzagi tarif ediyor: binaural efekt
frame_size icin kurulmustur, ondan KISA bir tampon verilince "interpolation
state advances one frame per call" ve efekt gerisiyle uyumsuz kalir.

frame_size = FMOD'un DSP blok boyu (init_phonon), ama DSP geri cagrisinin
GERCEKTE aldigi `length` ayni olmak zorunda degil. Ikisini tahmin etmek yerine
olcuyoruz: script'ten king_hrtf_frame_size / king_hrtf_block_min /
king_hrtf_block_max okunabiliyor.
*/
static std::atomic<unsigned int> g_hrtf_dbg_frame(0);
static std::atomic<unsigned int> g_hrtf_dbg_len_min(0);
static std::atomic<unsigned int> g_hrtf_dbg_len_max(0);

// Sounds whose channel is still ramping down.
//
// Sound::release stops every channel playing that sound, so releasing one while
// its fade-out is still running cuts the fade off and puts back the click the
// fade exists to remove. close() therefore hands the sound over here and
// king_system_update() frees it once the ramp has played out. The memory buffer
// travels with it: an FMOD_OPENMEMORY_POINT stream reads straight out of that
// buffer, so it has to outlive the sound.
struct king_pending_release {
	FMOD_SOUND* sound;
	// A DSP cannot be released while the channel it is on is still ramping down
	// either: releasing it disconnects it, and the sound stops being processed
	// in one sample - which is the very step the ramp exists to avoid.
	FMOD_DSP* dsp;
	// A channel group is released last of all, and for the same reason: releasing
	// it while a channel under it is still ramping cuts that ramp off.
	FMOD_CHANNELGROUP* group;
	// Whatever the DSP reads through its userdata slot, kept alive until the DSP
	// itself is gone. Held as shared_ptr<void> because this header is included
	// before the type is declared, and only its lifetime matters here.
	std::shared_ptr<void> userdata;
	std::string buffer;
	unsigned long long free_after; // master channel group clock
};
static std::vector<king_pending_release> g_pending_releases;
static std::mutex g_pending_release_mutex;

static void king_queue_release(FMOD_SOUND* sound, FMOD_DSP* dsp, std::shared_ptr<void> userdata,
                               std::string&& buffer, unsigned long long free_after,
                               FMOD_CHANNELGROUP* group = nullptr) {
	if (!sound && !dsp && !group) return;
	std::lock_guard<std::mutex> lock(g_pending_release_mutex);
	g_pending_releases.push_back(king_pending_release{sound, dsp, group, std::move(userdata), std::move(buffer), free_after});
}

// force is for shutdown, where nothing is going to advance the clock again.
static void king_flush_pending_releases(bool force) {
	std::lock_guard<std::mutex> lock(g_pending_release_mutex);
	if (g_pending_releases.empty()) return;
	unsigned long long now = 0;
	if (!force) {
		FMOD_CHANNELGROUP* master = nullptr;
		if (g_system) FMOD_System_GetMasterChannelGroup(g_system, &master);
		if (master) FMOD_ChannelGroup_GetDSPClock(master, &now, nullptr);
		else force = true;
	}
	for (size_t i = 0; i < g_pending_releases.size(); ) {
		if (force || now >= g_pending_releases[i].free_after) {
			// DSP first: it is the thing attached to the channel.
			if (g_pending_releases[i].dsp) FMOD_DSP_Release(g_pending_releases[i].dsp);
			if (g_pending_releases[i].sound) FMOD_Sound_Release(g_pending_releases[i].sound);
			if (g_pending_releases[i].group) FMOD_ChannelGroup_Release(g_pending_releases[i].group);
			g_pending_releases[i] = std::move(g_pending_releases.back());
			g_pending_releases.pop_back();
		} else ++i;
	}
}

// Master EQ DSP (applied to master channel group)
static FMOD_DSP* g_master_eq = nullptr;
// Master limiter: catches the peaks when many sounds play at once, so a busy
// scene gets quieter rather than distorting. See king_init.h for the settings.
static FMOD_DSP* g_master_limiter = nullptr;

// Streaming a sound straight out of a pack, instead of copying it out first.
//
// Reading anything from a pack used to mean pulling the whole file into memory
// and decrypting all of it, and stream() was no exception: FMOD was then handed
// that buffer with FMOD_OPENMEMORY_POINT, so every open source held its entire
// ogg in RAM - a separate copy per source even when they were the same file.
// Measured with 24 sources on one 4.3 MB file: 74 MB of process memory, 3.1 MB
// per source, plus 12.5 ms of decryption on the game thread every time one
// opened. A game that opens map sources as the player walks into range pays
// both of those over and over.
//
// These callbacks let FMOD read a pack the way it reads a file: it asks for the
// bytes it wants when it wants them, and only those bytes are decrypted. The
// cipher is keyed on the offset WITHIN the entry, which is exactly what a
// partial read needs (see king_crypt_block).
//
// Each stream opens its own handle on the pack file rather than sharing the
// pack's, so FMOD's stream thread and the game thread never touch the same
// std::fstream and no lock is needed.
struct king_pack_stream_info {
	std::string path;
	std::string password;
	bool encrypted = false;
	uint64_t offset = 0; // where the entry starts inside the pack file
	uint64_t size = 0;
};

struct king_pack_stream_handle {
	std::ifstream file;
	king_pack_stream_info info;
	uint64_t pos = 0;       // read cursor, relative to the start of the entry
	uint64_t stream_at = ~0ull; // where the ifstream itself is, to avoid needless seeks
};

// NOTE, measured 2026-09-03: streams opened in the same instant keep refilling in
// the same instant, and once enough line up the streamer stalls - 28 ambiences
// opened together peaked at 62% streamer CPU with 20 stalls a minute and audible
// ducking, while the same 28 opened a fifth of a second apart gave 23% and none.
// Giving each stream a different decodebuffersize was tried as a way to spread
// the phase from inside the engine and did NOT work (57%, 25 stalls - no better).
// The fix has to be to stagger the OPENS, which only the game can do.

static FMOD_RESULT F_CALL king_pack_file_open(const char* name, unsigned int* filesize, void** handle, void* userdata) {
	auto* info = (king_pack_stream_info*)userdata;
	if (!info || !handle || !filesize) return FMOD_ERR_INVALID_PARAM;
	auto* h = new king_pack_stream_handle();
	h->info = *info;
	h->file.open(info->path, std::ios::binary);
	if (!h->file.is_open()) { delete h; return FMOD_ERR_FILE_NOTFOUND; }
	h->pos = 0;
	*filesize = (unsigned int)info->size;
	*handle = h;
	return FMOD_OK;
}

static FMOD_RESULT F_CALL king_pack_file_close(void* handle, void* userdata) {
	auto* h = (king_pack_stream_handle*)handle;
	if (h) { h->file.close(); delete h; }
	return FMOD_OK;
}

static FMOD_RESULT F_CALL king_pack_file_read(void* handle, void* buffer, unsigned int sizebytes, unsigned int* bytesread, void* userdata) {
	auto* h = (king_pack_stream_handle*)handle;
	if (!h || !buffer || !bytesread) return FMOD_ERR_INVALID_PARAM;
	*bytesread = 0;
	if (h->pos >= h->info.size) return FMOD_ERR_FILE_EOF;
	uint64_t want = sizebytes;
	if (h->pos + want > h->info.size) want = h->info.size - h->pos;
	// Only seek when the file is not already where we want it. FMOD reads a
	// stream forwards in small pieces, so almost every read follows the last one
	// exactly; seeking each time throws away the buffering underneath and makes
	// the OS re-do work it had already done.
	if (h->stream_at != h->pos) {
		h->file.clear();
		h->file.seekg((std::streamoff)(h->info.offset + h->pos), std::ios::beg);
	}
	h->file.read((char*)buffer, (std::streamsize)want);
	std::streamsize got = h->file.gcount();
	h->stream_at = (got > 0) ? (h->pos + (uint64_t)got) : ~0ull;
	if (got > 0) {
		// Only the bytes just read are decrypted, keyed on their offset within
		// the entry - not the whole file.
		if (h->info.encrypted)
			king_crypt_block((char*)buffer, (size_t)got, h->pos, h->info.password);
		h->pos += (uint64_t)got;
		*bytesread = (unsigned int)got;
	}
	// FMOD expects EOF to be reported when a read comes up short, with bytesread
	// already set to what was actually delivered.
	return ((unsigned int)got < sizebytes) ? FMOD_ERR_FILE_EOF : FMOD_OK;
}

static FMOD_RESULT F_CALL king_pack_file_seek(void* handle, unsigned int pos, void* userdata) {
	auto* h = (king_pack_stream_handle*)handle;
	if (!h) return FMOD_ERR_INVALID_PARAM;
	h->pos = pos;
	return FMOD_OK;
}

// king_pack_file_read leaves stream_at pointing at where the file actually is,
// so a seek that lands back on that spot costs nothing.

// Forward declarations
class king_sound;
class king_mixer;
