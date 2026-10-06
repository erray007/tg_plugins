#pragma once

/* PACK AND ENCRYPTION support, which is the prerequisite for everything else.
 *
 * The game's sounds are encrypted, so without this tg_audio runs and is
 * silent - and a silent game cannot show the artefact the capture was built to
 * find. The user's call: pack support with encryption is mandatory, because
 * testing the real sounds is the point.
 *
 * THE FORMAT IS READ FROM THE OLD ENGINE, THE CODE IS NOT. Nothing is copied
 * from king_audio_engine - that rule stands, and it was about its broken audio
 * path. A pack is an on-disk DATA FORMAT, and existing files have to keep
 * working, so the byte layout and the cipher are necessarily the same. They
 * were taken from king_common.h by reading the spec and writing this fresh.
 *
 * TWO CONTAINERS, and the distinction matters because the game leans on the
 * second one:
 *
 *   king_pack          a MAPK container file
 *   king_virtual_pack  a DIRECTORY of individually encrypted files
 *
 * The game's real sound source is the virtual pack: set_sound_pack() opens a
 * directory and hands it to set_default_pack, after which load("foo.ogg")
 * resolves through it (king_sound.h:760 picks the explicit pack or the default
 * one). So a directory of encrypted files is the common path, not the
 * exotic one.
 *
 * MAPK LAYOUT
 *   header, 32 bytes   magic 'MAPK' u32, version u16, flags u8 (bit0 =
 *                      encrypted), salt[16], reserved[9]
 *   payload            each entry's bytes at its own offset
 *   directory          count u32, then per entry: namelen u16, name,
 *                      offset u64, size u64
 *   footer, 12 bytes   directory offset u64, magic 'KPAM' u32, at EOF-12
 *
 * CIPHER
 *   byte at entry-relative position p is XORed with
 *       pwd[p % pwd.length] ^ (unsigned char)((p * 1664525 + 1013904223) >> 24)
 *   It is a pure function of the position, which is what makes random access
 *   and streaming possible at all. The salt is stored in the header and is
 *   NOT part of the cipher - worth stating, because a reader who assumed
 *   otherwise would decrypt to noise and blame the audio path.
 *   Position is relative to the ENTRY, not to the pack file: a whole-file read
 *   starts at 0 and a partial read starts at its own offset within the entry.
 */

#include <cstdint>
#include <cstdio>
#include <filesystem>
#include <map>
#include <string>
#include <vector>

static inline unsigned char tga_sifre_bayti(unsigned long long p, const std::string& pwd) {
	const size_t n = pwd.length();
	if (!n) return 0;
	const unsigned char taban = (unsigned char)pwd[(size_t)(p % n)];
	const std::uint32_t kaos = (std::uint32_t)(p * 1664525ull + 1013904223ull);
	return (unsigned char)(taban ^ (unsigned char)(kaos >> 24));
}

/* Decrypts in place. baslangic is the position of data[0] WITHIN THE ENTRY. */
static void tga_sifre_coz(char* data, size_t len, unsigned long long baslangic,
	const std::string& pwd) {
	const size_t n = pwd.length();
	if (!n || !len || !data) return;
	size_t pi = (size_t)(baslangic % n);
	std::uint32_t kaos = (std::uint32_t)(baslangic * 1664525ull + 1013904223ull);
	for (size_t i = 0; i < len; i++) {
		data[i] = (char)((unsigned char)data[i]
			^ (unsigned char)pwd[pi] ^ (unsigned char)(kaos >> 24));
		if (++pi == n) pi = 0;
		kaos += 1664525u;
	}
}

struct tga_pack_base {
	int ref = 1;
	void add_ref() { ref++; }
	void release() { if (--ref <= 0) delete this; }
	virtual ~tga_pack_base() {}

	virtual bool acik() const = 0;
	virtual bool oku(const std::string& ad, std::vector<char>& cik) = 0;
	virtual bool var(const std::string& ad) = 0;
	virtual void liste(std::vector<std::string>& cik) = 0;
};

/* ---- a directory of individually encrypted files ---- */
struct tga_virtual_pack : tga_pack_base {
	std::string kok;
	std::string sifre;
	bool open_ok = false;

	bool open(const std::string& dizin, const std::string& pwd) {
		open_ok = false;
		kok.clear();
		sifre = pwd;
		std::error_code ec;
		/* A MISSING DIRECTORY IS A FAILURE, and this is a deliberate
		difference from the old engine: king_virtual_pack::open created the
		directory and returned true, so a wrong path reported success and the
		game went quiet with nothing to point at. Reporting false here turns
		that into a visible failure at the call site. */
		if (!std::filesystem::exists(dizin, ec) || ec) return false;
		if (!std::filesystem::is_directory(dizin, ec) || ec) return false;
		kok = dizin;
		open_ok = true;
		return true;
	}

	void close() { open_ok = false; kok.clear(); sifre.clear(); }
	bool acik() const override { return open_ok; }

	std::string tam_yol(const std::string& ad) const {
		std::filesystem::path p(kok);
		p /= ad;
		return p.string();
	}

	bool var(const std::string& ad) override {
		if (!open_ok) return false;
		std::error_code ec;
		return std::filesystem::is_regular_file(tam_yol(ad), ec) && !ec;
	}

	bool oku(const std::string& ad, std::vector<char>& cik) override {
		cik.clear();
		if (!open_ok) return false;
		std::FILE* f = std::fopen(tam_yol(ad).c_str(), "rb");
		if (!f) return false;
		std::fseek(f, 0, SEEK_END);
		const long uzunluk = std::ftell(f);
		if (uzunluk <= 0) { std::fclose(f); return false; }
		std::fseek(f, 0, SEEK_SET);
		cik.resize((size_t)uzunluk);
		const size_t okunan = std::fread(cik.data(), 1, cik.size(), f);
		std::fclose(f);
		if (okunan != cik.size()) { cik.clear(); return false; }
		/* An empty password means the files are plain, which is a legitimate
		configuration and not a reason to fail. */
		if (!sifre.empty()) tga_sifre_coz(cik.data(), cik.size(), 0, sifre);
		return true;
	}

	void liste(std::vector<std::string>& cik) override {
		cik.clear();
		if (!open_ok) return;
		std::error_code ec;
		for (std::filesystem::recursive_directory_iterator it(kok, ec), son;
			it != son && !ec; it.increment(ec)) {
			if (!it->is_regular_file(ec) || ec) continue;
			std::error_code ec2;
			std::filesystem::path goreli = std::filesystem::relative(it->path(), kok, ec2);
			if (ec2) continue;
			std::string s = goreli.generic_string();
			if (!s.empty()) cik.push_back(s);
		}
	}
};

/* ---- the MAPK container ---- */
struct tga_mapk_pack : tga_pack_base {
	struct giris {
		std::uint64_t offset = 0;
		std::uint64_t size = 0;
	};
	std::string yol;
	std::string sifre;
	bool sifreli = false;
	bool open_ok = false;
	std::map<std::string, giris> tablo;

	static const std::uint32_t MAGIC = 0x4B50414Du;
	static const std::uint32_t FOOTER_MAGIC = 0x4D41504Bu;

	bool open(const std::string& dosya, const std::string& pwd) {
		close();
		sifre = pwd;
		std::FILE* f = std::fopen(dosya.c_str(), "rb");
		if (!f) return false;

		/* Header first: a file that is not a pack must be rejected before any
		offset from it is trusted. */
		unsigned char h[32];
		if (std::fread(h, 1, sizeof(h), f) != sizeof(h)) { std::fclose(f); return false; }
		std::uint32_t magic = 0;
		std::memcpy(&magic, h, 4);
		if (magic != MAGIC) { std::fclose(f); return false; }
		sifreli = (h[6] & 1) != 0;

		/* Footer sits at the very end and carries the directory's position. */
		if (std::fseek(f, -12, SEEK_END) != 0) { std::fclose(f); return false; }
		unsigned char ft[12];
		if (std::fread(ft, 1, sizeof(ft), f) != sizeof(ft)) { std::fclose(f); return false; }
		std::uint64_t dir_offset = 0;
		std::uint32_t fmagic = 0;
		std::memcpy(&dir_offset, ft, 8);
		std::memcpy(&fmagic, ft + 8, 4);
		if (fmagic != FOOTER_MAGIC) { std::fclose(f); return false; }

		if (std::fseek(f, (long)dir_offset, SEEK_SET) != 0) { std::fclose(f); return false; }
		std::uint32_t adet = 0;
		if (std::fread(&adet, 1, 4, f) != 4) { std::fclose(f); return false; }
		for (std::uint32_t i = 0; i < adet; i++) {
			std::uint16_t n = 0;
			if (std::fread(&n, 1, 2, f) != 2) { std::fclose(f); return false; }
			std::string ad;
			ad.resize(n);
			if (n && std::fread(&ad[0], 1, n, f) != n) { std::fclose(f); return false; }
			giris g;
			if (std::fread(&g.offset, 1, 8, f) != 8) { std::fclose(f); return false; }
			if (std::fread(&g.size, 1, 8, f) != 8) { std::fclose(f); return false; }
			tablo[ad] = g;
		}
		std::fclose(f);
		yol = dosya;
		open_ok = true;
		return true;
	}

	void close() { open_ok = false; tablo.clear(); yol.clear(); sifre.clear(); sifreli = false; }
	bool acik() const override { return open_ok; }

	bool var(const std::string& ad) override {
		return open_ok && tablo.find(ad) != tablo.end();
	}

	bool oku(const std::string& ad, std::vector<char>& cik) override {
		cik.clear();
		if (!open_ok) return false;
		std::map<std::string, giris>::const_iterator it = tablo.find(ad);
		if (it == tablo.end()) return false;
		std::FILE* f = std::fopen(yol.c_str(), "rb");
		if (!f) return false;
		if (std::fseek(f, (long)it->second.offset, SEEK_SET) != 0) {
			std::fclose(f);
			return false;
		}
		cik.resize((size_t)it->second.size);
		const size_t okunan = cik.empty() ? 0 : std::fread(cik.data(), 1, cik.size(), f);
		std::fclose(f);
		if (okunan != cik.size()) { cik.clear(); return false; }
		/* Position 0: the cipher counts from the start of the ENTRY, not of
		the pack file. */
		if (sifreli && !sifre.empty()) tga_sifre_coz(cik.data(), cik.size(), 0, sifre);
		return true;
	}

	void liste(std::vector<std::string>& cik) override {
		cik.clear();
		for (std::map<std::string, giris>::const_iterator i = tablo.begin();
			i != tablo.end(); ++i) {
			cik.push_back(i->first);
		}
	}
};

/* The pack a load() with no explicit pack resolves through. The game sets it
 * once at startup (set_sound_pack -> set_default_pack) and every sound after
 * that comes from it, so this one pointer is what makes the game audible. */
static tga_pack_base* g_tga_default_pack = nullptr;

static void tga_set_default_pack_base(tga_pack_base* p) {
	if (g_tga_default_pack == p) return;
	if (p) p->add_ref();
	if (g_tga_default_pack) g_tga_default_pack->release();
	g_tga_default_pack = p;
}
