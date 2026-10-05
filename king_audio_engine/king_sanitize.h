#pragma once
/*
king_sanitize.h -- MASTER ZINCIRININ BASINDA NaN/Inf TEMIZLEYICI.

NEDEN VAR (2026-10-05, kullanici raporu): bir citirti olayindan sonra OYUNUN
BUTUN SESLERI sustu, oyun kapanirken bir "pit" sesi geldi, VE Windows'un butun
sesi -- NVDA'nin konusmasi dahil -- bir anlik kisilip acildi. Yani olay oyunun
miksinin DISINA tasti.

Dort belirti birlikte tek bir seye isaret ediyor: mikse NaN ya da Inf girmesi.
  * Gecersiz bir deger master limiter'i gorur, her seyi sifira kisar -> butun
    sesler susar.
  * Limiter ve THREE_EQ IIR: durumuna bir NaN girerse SONSUZA KADAR NaN uretir.
    Bu yuzden susma kalici oldu; normalde 1000 ms'lik bırakma suresiyle bir
    saniyede toparlanirdi.
  * Cihaz birakilirken "pit".
  * WASAPI'ye NaN beslemek Windows ses motorunu bozar; surec kapaninca mikser
    toparlanir, o anlik kisilma da bu.

VE ASIL DELIK: FMOD_INIT_CLIP_OUTPUT (king_init.h:101) NaN'i KIRPMAZ. NaN ile
yapilan her karsilastirma false dondugu icin `if (v > 1) v = 1;` tipi bir
sinirlama NaN'a hic dokunmaz. Yani "ciktiyi [-1,1] icinde tutuyoruz" korumasi
tam bu durumda ise yaramaz.

Bu DSP master zincirinin BASINA takiliyor: EQ ve limiter'dan ONCE, yani ikisinin
durumu hicbir zaman zehirlenmiyor. Olabilecek en kotu sey artik bir kare
sessizlik, kalici sessizlik degil.

AYRICA OLCUM ARACI: sayilan ornek sayisi ve son olayin zamani script'ten
okunabiliyor (king_nonfinite_count / king_nonfinite_last). NaN'in gercekten
olup olmadigini TAHMIN etmek yerine olcmeyi saglar -- bu projede defalarca
yanlis hipoteze gidildi, sayac o yolu kapatiyor.

MALIYET: ornek basina bir std::isfinite. Master zincirinde kare basina
512 x 2 ornek, yani olculebilir bir yuk degil; ve karsiliginda kalici
sessizlik riskini tamamen kaldiriyor.
*/

#include <atomic>
#include <cmath>
#include <cstring>

static FMOD_DSP* g_sanitize_dsp = nullptr;
static FMOD_DSP_DESCRIPTION g_sanitize_dsp_desc;
/* Temizlenen ornek SAYISI (toplam) ve en son hangi blokta oldugu. Ses
ipliginden yazilip oyun ipliginden okunuyor, o yuzden atomik. */
static std::atomic<unsigned long long> g_nonfinite_count(0);
static std::atomic<unsigned long long> g_nonfinite_last_block(0);
static std::atomic<unsigned long long> g_sanitize_blocks(0);
/* Sonlu ama tavani asan ornekler: ayri sayilıyor, cunku NaN ile devasa deger
AYRI arizalar ve hangisinin oldugunu bilmek kaynagi daraltiyor. */
static std::atomic<unsigned long long> g_clamped_count(0);
static std::atomic<unsigned long long> g_clamped_last_block(0);
/* Gorulen en buyuk genlik (kesilmeden once). "En kotu ne gordun" sorusu. */
static std::atomic<float> g_peak_seen(0.0f);
/* Kesme tavani. 2.0 = +6 dBFS. Mesru miks limiter'dan once 1.0'i gecebilir;
2.0'i asmasi icin bir sey patlamis olmali. Gereksiz kesme yaptigi olculurse
script'ten yukari cekilebilir. */
static float g_sanitize_ceiling = 2.0f;
/*
RAPORLAMA ESIGI KESME ESIGINDEN AYRI (1.0 = tam olcek).

Kullanici "bazi yuksek seviyeli citirtilarda uyari gelmedi" dedi ve hakli:
kesme 2.0'da oldugu icin 1.5'te patlayan bir olay hic raporlanmiyordu.
Ama kesme esigini dusurmek mesru bir yuksek miksi bozar -- limiter tam bunun
icin var. Cozum iki esigi AYIRMAK: 1.0 ustu her ornek SAYILIYOR (ama
dokunulmuyor), 2.0 ustu ayrica KESILIYOR.
*/
static float g_report_ceiling = 1.0f;
static std::atomic<unsigned long long> g_over_count(0);

static FMOD_RESULT F_CALL sanitize_dsp_process(FMOD_DSP_STATE* state, unsigned int length,
	const FMOD_DSP_BUFFER_ARRAY* inbufferarray, FMOD_DSP_BUFFER_ARRAY* outbufferarray,
	FMOD_BOOL inputsidle, FMOD_DSP_PROCESS_OPERATION op) {
	if (op == FMOD_DSP_PROCESS_QUERY) {
		if (outbufferarray && inbufferarray) {
			outbufferarray->speakermode = inbufferarray->speakermode;
			outbufferarray->buffernumchannels[0] = inbufferarray->buffernumchannels[0];
		}
		/* Girisler bossa da calismaya devam: bir NaN tam da seslerin bittigi
		anda (kanal kapanirken, suzgec kuyrugu bosalirken) dogabilir ve o blogu
		atlamak korumayi tam gerekli oldugu yerde devre disi birakir. */
		return FMOD_OK;
	}
	if (!inbufferarray || !outbufferarray || !inbufferarray->buffers || !outbufferarray->buffers)
		return FMOD_OK;

	float* in = inbufferarray->buffers[0];
	float* out = outbufferarray->buffers[0];
	int channels = inbufferarray->buffernumchannels[0];
	unsigned int samples = length * (unsigned int)channels;

	unsigned long long blok = g_sanitize_blocks.fetch_add(1, std::memory_order_relaxed) + 1;

	if (inputsidle) {
		memset(out, 0, samples * sizeof(float));
		return FMOD_OK;
	}

	/*
	NaN YETMEZ -- SONLU AMA DEVASA DEGERLER DE KESILMELI. (2026-10-05, olculdu)

	Kullanicinin isaretledigi olayda (kayit t=157.61) NaN sayaci SIFIR kaldi ama
	su oldu:
	    t=157.6030  SAG kanal 30251/32768 = 0.923'e sicradi
	    t=157.6130  SOL kanal 30934 = 0.9440'a CIVILENDI, SAG 1572'ye cokdu
	    t=157.6140  SOL 30934        t=157.6160  SOL 30934
	    t=157.6290  ikisi birden 300-1300'e dustu
	0.9440 TAM OLARAK master limiter'in tavani (CEILING -0.5 dB ->
	10^(-0.5/20) = 0.9441). Yani limiter tavanina dayanmis, sonra kazanci
	kisip butun miksi 20 dB asagi cekmis ve saniyelerce orada tutmus
	(RELEASETIME 1000 ms). Kullanicinin iki tarifi de bu: tavana dayanan kisa
	patlama "CD takilmasi", ardindan gelen kisilma "sesler azaldi".

	Limiter'in 20 dB kismasi icin tavanin ~20 dB ustunde bir tepe gormesi
	gerekir, yani genligi ~9-10 olan bir ornek. Sonlu oldugu icin isfinite
	kontrolu onu GECIRIYORDU.

	Mesru bir miks limiter'dan ONCE 1.0'i gecebilir -- limiter tam bunun icin
	var. Ama 2.0'i (+6 dBFS) asmasi icin ya cok sayida ses ayni fazda toplanmali
	ya da bir sey patlamis olmali. Tavan script'ten ayarlanabilir
	(king_sanitize_ceiling) ki gereksiz kesme yaptigi anlasilirsa yukari
	cekilebilsin.

	Kesmenin bozulmasi, saniyelerce 20 dB kisilmaya gore cok daha iyi bir takas:
	biri tek bir blogu etkiler, oburu butun miksi saniyelerce.

	AYRICA TEPE OLCULUYOR: kesilen en buyuk genlik kaydediliyor. Bir dahaki
	olayda buyuklugu bilmek "10 kat kazanc" ile "1000 kat iraksama" arasini
	ayirir -- yani kaynagi daraltir.
	*/
	unsigned int bozuk = 0, kesik = 0, asan = 0;
	const float tavan = g_sanitize_ceiling;
	const float rapor = g_report_ceiling;
	float en_buyuk = 0.0f;
	for (unsigned int i = 0; i < samples; i++) {
		float v = in[i];
		if (!std::isfinite(v)) { v = 0.0f; bozuk++; }
		else {
			const float a = (v < 0.0f) ? -v : v;
			if (a > en_buyuk) en_buyuk = a;
			if (a > rapor) asan++;
			if (a > tavan) { v = (v < 0.0f) ? -tavan : tavan; kesik++; }
		}
		out[i] = v;
	}
	if (bozuk) {
		g_nonfinite_count.fetch_add(bozuk, std::memory_order_relaxed);
		g_nonfinite_last_block.store(blok, std::memory_order_relaxed);
	}
	if (kesik) {
		g_clamped_count.fetch_add(kesik, std::memory_order_relaxed);
		g_clamped_last_block.store(blok, std::memory_order_relaxed);
	}
	if (asan) g_over_count.fetch_add(asan, std::memory_order_relaxed);
	/* Tepe her blokta DEGIL, yalnizca rekor kirildiginda guncelleniyor: oyun
	ipligi onu nadiren okuyor ve "en kotu ne gordun" sorusunun cevabi lazim. */
	{
		float eski = g_peak_seen.load(std::memory_order_relaxed);
		if (en_buyuk > eski) g_peak_seen.store(en_buyuk, std::memory_order_relaxed);
	}
	return FMOD_OK;
}

static void init_sanitize_dsp_desc() {
	memset(&g_sanitize_dsp_desc, 0, sizeof(g_sanitize_dsp_desc));
	strncpy(g_sanitize_dsp_desc.name, "King Sanitize", sizeof(g_sanitize_dsp_desc.name) - 1);
	g_sanitize_dsp_desc.version = 0x00010000;
	g_sanitize_dsp_desc.numinputbuffers = 1;
	g_sanitize_dsp_desc.numoutputbuffers = 1;
	g_sanitize_dsp_desc.read = nullptr;
	g_sanitize_dsp_desc.process = sanitize_dsp_process;
}

/*
!!! DSP_TAIL, DSP_HEAD DEGIL !!! (2026-10-05, olculdu ve duzeltildi)

Ilk surum DSP_HEAD kullaniyordu ve yorumunda "en son eklenen en onde kosar"
yaziyordu. YANLISTI. FMOD'da (fmod_common.h:596-601) zincir su yonde:

    girisler -> DSP_TAIL (-3) -> FADER (-2) -> ... -> DSP_HEAD (-1) -> cikis

yani HEAD zincirin CIKIS ucu ve oraya eklenen sey EN SON kosar. Temizleyici
boylece LIMITER'DAN SONRA kosuyordu ve zaten kisilmis ciktiyi (<= 0.944)
goruyordu -- hicbir seyi yakalayamazdi.

BU SESSIZCE YANLIS OLCUM URETTI: kullanici 347 ve 134 saniyelik iki avda
artefakti duydu, kesme sayaci iki kez de SIFIR dedi ve ben "demek deger 2.0'i
asmiyor" diye rapor ettim. Oysa ayni kayitta limiter TEK BIR 50 ms adiminda
42 dB kisiyordu (t=112.20 tepe 0.9440 -> t=112.25 -55.2 dB), yani girisin
genligi ~119'du. Sayac onu goremiyordu cunku yanlis yerdeydi.

TAIL'e takmak girislerin toplandigi noktaya, fader ve EQ/limiter'dan ONCE
koyuyor -- yani ham toplami gorur, devasa degeri keser ve limiter o darbeyi
hic gormez.
*/
static void king_sanitize_attach() {
	if (!g_system || g_sanitize_dsp) return;
	init_sanitize_dsp_desc();
	if (FMOD_System_CreateDSP(g_system, &g_sanitize_dsp_desc, &g_sanitize_dsp) != FMOD_OK) {
		g_sanitize_dsp = nullptr;
		return;
	}
	FMOD_CHANNELGROUP* master = nullptr;
	FMOD_System_GetMasterChannelGroup(g_system, &master);
	if (!master) {
		FMOD_DSP_Release(g_sanitize_dsp);
		g_sanitize_dsp = nullptr;
		return;
	}
	FMOD_ChannelGroup_AddDSP(master, FMOD_CHANNELCONTROL_DSP_TAIL, g_sanitize_dsp);
}
