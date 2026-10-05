#pragma once
/*
king_phonon_scene.h -- GEOMETRI VE YAYILIMI STEAM AUDIO'YA DEVREDER.

NEDEN VAR (2026-10-05, kullanici karari: "her seyi steam audio ya devredelim
gitsin"). Olculen durum: king Steam Audio'nun 14 sembolunu kullaniyor, legacy
40, ltw_audio 41. Eksik olan tam olarak YAYILIM YARISI:

    iplScene / iplStaticMesh          -> king geometriyi kendi kutu/isin
                                         koduyla tutuyor (king_environment.h)
    iplSimulator / iplSource          -> yayilim cozucu HIC YOK
    iplSimulatorRunDirect             -> ayni
    iplDirectEffect                   -> mesafe sonumlemesi, hava emilimi ve
                                         okluzyon UCU DE elle yazilmis
    iplReflectionEffect + ambisonics  -> yansima hic yok

Ve elle yazilan her katman blok basina ziplayabilen bir parametre. Aylardir
kovalanan citirti tam bu sinifdan cikti: esikli sert bypass gecikmeli bir
degerin esiginde salinip kuru/binaural arasinda atliyordu
([[citirti-kok-neden]] -- king_hrtf.h'de capraz gecisle duzeltildi, 21 -> 1,
ama kullanici "hala var, azaldi, legacy seviyesine inmedi" dedi).

MEVCUT YOL BOZULMUYOR. Burada kurulan Steam Audio sahnesi, king_environment.h
icindeki elle yazilmis sahnenin YANINA kuruluyor ve bir anahtarla secilebiliyor
(king_phonon_propagation). Boylece:
  * regresyon riski yok, eski davranis bir deger degisikligiyle geri geliyor;
  * iki yol KULAKLA ve OLCUMLE karsilastirilabiliyor (client/tools/zz_ikiz_*);
  * kanitlandiktan sonra eski kod silinebilir.

SCRIPT API DEGISMIYOR. sound_environment_add_wall / add_platform /
remove_wall / add_material / reset / commit aynen duruyor; bu dosya onlarin
arkasina baglaniyor. add_material'in imzasi zaten IPLMaterial'in alan duzeni
(absorption[3], scattering, transmission[3]), yani API bastan bu modele gore
tasarlanmis.

LEGACY'DEN IKI YERDE BILEREK AYRILIYOR:
  1) MESH KALDIRMA: legacy'de iplStaticMeshRemove/Release YOK (yalniz ekliyor).
     TG'nin geometrisi DINAMIK -- kapi ve pencere acilip kapaniyor, submap
     delikleri yeniden yaziliyor -- yani kaldiramamak kabul edilemez. ltw_audio
     bu iki sembole sahip ve biz de onu izliyoruz.
  2) MONO DOWNMIX YOK: legacy direct effect'i mono tamponla suruyor
     (sound.cpp mono_inbuffer). king_hrtf.h'de bunun OLCULMUS reddi yazili:
     bu oyunun stereo dosyalari gercek stereo kayitlar, kanallari 0.78
     korelasyonla, ve mono'ya toplamak yone gore degisen %53 kayip veriyor.
     IPLDirectEffectSettings.numChannels kaynagin kanal sayisi olarak
     kuruluyor, yani downmix hic olmuyor.
*/

#include <mutex>
#include <string>
#include <unordered_map>
#include <vector>

/* Devretme anahtari. Varsayilan KAPALI: bu dosya once kurulup olculecek,
davranisi degistirmek ayri bir karar. Script'ten king_phonon_propagation. */
static bool g_phonon_propagation = false;

/* Sahne ve cozucu. iplSceneCreate/iplSimulatorCreate yalniz ilk ihtiyacta
kosuyor (init_phonon zaten context ve hrtf kuruyor, ama sahne geometri
gelmeden gereksiz). */
static IPLScene g_ipl_scene = nullptr;
static IPLSimulator g_ipl_simulator = nullptr;
static std::mutex g_ipl_scene_mutex;
static bool g_ipl_scene_dirty = false;

/* Malzeme tablosu. IPLStaticMesh malzemeyi INDEKSLE istiyor, yani tablo
sahnenin omru boyunca kararli kalmali: bir kez eklenen malzeme SILINMEZ,
yalnizca uzerine yazilir. Silmek, daha once eklenmis mesh'lerin indekslerini
kaydirir ve sessizce yanlis malzeme verir. */
static std::vector<IPLMaterial> g_ipl_materials;
static std::unordered_map<std::string, int> g_ipl_material_index;

struct ipl_wall {
	IPLStaticMesh mesh = nullptr;
	int id = -1;
};
static std::vector<ipl_wall> g_ipl_walls;

static int ipl_material_slot(const std::string& name) {
	auto it = g_ipl_material_index.find(name);
	if (it != g_ipl_material_index.end()) return it->second;
	return -1;
}

/*
Malzeme ekle ya da uzerine yaz. Indeks KARARLI kalir (yukaridaki nota bak).
Donen deger tablo indeksi.

ALAN ESLESMESI dogrudan: script zaten abs_low/mid/high, scattering,
trans_low/mid/high veriyor ve IPLMaterial tam bunu bekliyor. Tek dikkat:
IPLMaterial'in absorption/transmission dizileri LOW, MID, HIGH sirasinda.
*/
static int ipl_material_set(const std::string& name,
	float abs_low, float abs_mid, float abs_high,
	float scattering,
	float trans_low, float trans_mid, float trans_high) {
	IPLMaterial m{};
	m.absorption[0] = abs_low;  m.absorption[1] = abs_mid;  m.absorption[2] = abs_high;
	m.scattering = scattering;
	m.transmission[0] = trans_low; m.transmission[1] = trans_mid; m.transmission[2] = trans_high;
	int slot = ipl_material_slot(name);
	if (slot >= 0) { g_ipl_materials[(size_t)slot] = m; return slot; }
	g_ipl_materials.push_back(m);
	slot = (int)g_ipl_materials.size() - 1;
	g_ipl_material_index[name] = slot;
	return slot;
}

static bool ipl_scene_ensure() {
	if (g_ipl_scene) return true;
	if (!g_phonon_context) return false;
	IPLSceneSettings ss{};
	ss.type = IPL_SCENETYPE_DEFAULT;
	if (iplSceneCreate(g_phonon_context, &ss, &g_ipl_scene) != IPL_STATUS_SUCCESS) {
		g_ipl_scene = nullptr;
		return false;
	}
	return true;
}

/*
KUTUYU UCGENE CEVIRIR. Steam Audio sahnesi ucgen ister; bir eksen hizali kutu
8 koseli ve 12 ucgenli.

SARIM YONU (winding) onemli: Steam Audio okluzyon icin isin-ucgen kesisimi
kullaniyor ve transmission'i yuzun hangi tarafindan gecildigine gore
uyguluyor. Asagidaki 12 ucgen DISA bakacak sekilde siralandi (sag el kurali,
normal kutudan disa dogru). Yanlis sarimla duvar "ters" olur ve icinde duran
dinleyici onu hic duymaz.

Tamponlar STATIK DEGIL: iplStaticMeshCreate verileri kopyalar, yani cagri
dondukten sonra yerel diziler serbest kalabilir.
*/
static IPLStaticMesh ipl_box_mesh(float minx, float maxx, float miny, float maxy,
	float minz, float maxz, int material_slot) {
	if (!g_ipl_scene) return nullptr;
	if (material_slot < 0 || (size_t)material_slot >= g_ipl_materials.size()) return nullptr;

	IPLVector3 verts[8] = {
		{minx, miny, minz}, {maxx, miny, minz}, {maxx, maxy, minz}, {minx, maxy, minz},
		{minx, miny, maxz}, {maxx, miny, maxz}, {maxx, maxy, maxz}, {minx, maxy, maxz},
	};
	IPLTriangle tris[12] = {
		{{0, 2, 1}}, {{0, 3, 2}},   // minz yuzu
		{{4, 5, 6}}, {{4, 6, 7}},   // maxz yuzu
		{{0, 1, 5}}, {{0, 5, 4}},   // miny yuzu
		{{3, 7, 6}}, {{3, 6, 2}},   // maxy yuzu
		{{0, 4, 7}}, {{0, 7, 3}},   // minx yuzu
		{{1, 2, 6}}, {{1, 6, 5}},   // maxx yuzu
	};
	IPLint32 mats[12];
	for (int i = 0; i < 12; i++) mats[i] = material_slot;

	IPLStaticMeshSettings ms{};
	ms.numVertices = 8;
	ms.numTriangles = 12;
	ms.numMaterials = (IPLint32)g_ipl_materials.size();
	ms.vertices = verts;
	ms.triangles = tris;
	ms.materialIndices = mats;
	ms.materials = g_ipl_materials.data();

	IPLStaticMesh mesh = nullptr;
	if (iplStaticMeshCreate(g_ipl_scene, &ms, &mesh) != IPL_STATUS_SUCCESS) return nullptr;
	return mesh;
}

/* id ile adreslenen duvari DEGISTIRIR (ayni id tekrar gelirse eskisi
kaldirilir). king_environment.h'deki env_wall_add ile ayni sozlesme ve ayni
gerekce: oradaki "!!! IDEMPOTENT !!!" notu, ayni duvarin ucuncu kez
eklenmesinin kesimi 800 Hz'den 201 Hz'e cektigini olcmus. */
static bool ipl_scene_add_wall(int id, float minx, float maxx, float miny, float maxy,
	float minz, float maxz, const std::string& material_name) {
	std::lock_guard<std::mutex> lock(g_ipl_scene_mutex);
	if (!ipl_scene_ensure()) return false;
	int slot = ipl_material_slot(material_name);
	if (slot < 0) {
		/* Taninmayan malzeme sessizce "generic" olmasin: bir tipin tabloya
		eklenmemis olmasi cagiranin hatasi ve sessizce yanlis sesle devam etmek
		o hatayi gizler. */
		return false;
	}
	for (size_t i = 0; i < g_ipl_walls.size(); i++) {
		if (g_ipl_walls[i].id != id || id < 0) continue;
		if (g_ipl_walls[i].mesh) {
			iplStaticMeshRemove(g_ipl_walls[i].mesh, g_ipl_scene);
			iplStaticMeshRelease(&g_ipl_walls[i].mesh);
		}
		g_ipl_walls.erase(g_ipl_walls.begin() + (long)i);
		break;
	}
	IPLStaticMesh mesh = ipl_box_mesh(minx, maxx, miny, maxy, minz, maxz, slot);
	if (!mesh) return false;
	iplStaticMeshAdd(mesh, g_ipl_scene);
	ipl_wall w;
	w.mesh = mesh;
	w.id = id;
	g_ipl_walls.push_back(w);
	g_ipl_scene_dirty = true;
	return true;
}

static bool ipl_scene_remove_wall(int id) {
	std::lock_guard<std::mutex> lock(g_ipl_scene_mutex);
	if (!g_ipl_scene) return false;
	for (size_t i = 0; i < g_ipl_walls.size(); i++) {
		if (g_ipl_walls[i].id != id) continue;
		if (g_ipl_walls[i].mesh) {
			iplStaticMeshRemove(g_ipl_walls[i].mesh, g_ipl_scene);
			iplStaticMeshRelease(&g_ipl_walls[i].mesh);
		}
		g_ipl_walls.erase(g_ipl_walls.begin() + (long)i);
		g_ipl_scene_dirty = true;
		return true;
	}
	return false;
}

static void ipl_scene_reset() {
	std::lock_guard<std::mutex> lock(g_ipl_scene_mutex);
	for (size_t i = 0; i < g_ipl_walls.size(); i++) {
		if (!g_ipl_walls[i].mesh) continue;
		if (g_ipl_scene) iplStaticMeshRemove(g_ipl_walls[i].mesh, g_ipl_scene);
		iplStaticMeshRelease(&g_ipl_walls[i].mesh);
	}
	g_ipl_walls.clear();
	g_ipl_scene_dirty = true;
	/* Malzeme tablosu KALIYOR: indeksleri kararli olmali ve oyun onlari bir kez
	kuruyor (env_init_materials_once). Sahne sifirlanmasi geometriyi atar,
	malzeme sozlugunu atmaz. */
}

/*
iplSceneCommit yalniz geometri DEGISTIYSE kosar. Bu bir optimizasyon degil
dogruluk meselesi: commit sahneyi yeniden insa ediyor ve her karede cagirmak
hem pahali hem de cozucunun o an okudugu veriyi degistiriyor.
*/
static void ipl_scene_commit() {
	std::lock_guard<std::mutex> lock(g_ipl_scene_mutex);
	if (!g_ipl_scene || !g_ipl_scene_dirty) return;
	iplSceneCommit(g_ipl_scene);
	if (g_ipl_simulator) {
		iplSimulatorSetScene(g_ipl_simulator, g_ipl_scene);
		iplSimulatorCommit(g_ipl_simulator);
	}
	g_ipl_scene_dirty = false;
}

static bool ipl_simulator_ensure() {
	if (g_ipl_simulator) return true;
	if (!g_phonon_context || !ipl_scene_ensure()) return false;
	IPLSimulationSettings ss{};
	/* Simdilik YALNIZ DIRECT. Yansima (RunReflections + ReflectionEffect +
	ambisonics decode) ayri bir adim: once mesafe/okluzyon/hava emilimi
	devredilip KULAKLA dogrulanacak, cunku ikisini birden acmak hangisinin ne
	yaptigini ayirt edilemez kilar. */
	ss.flags = IPL_SIMULATIONFLAGS_DIRECT;
	ss.sceneType = IPL_SCENETYPE_DEFAULT;
	ss.frameSize = g_phonon_audio_settings.frameSize;
	ss.samplingRate = g_phonon_audio_settings.samplingRate;
	if (iplSimulatorCreate(g_phonon_context, &ss, &g_ipl_simulator) != IPL_STATUS_SUCCESS) {
		g_ipl_simulator = nullptr;
		return false;
	}
	iplSimulatorSetScene(g_ipl_simulator, g_ipl_scene);
	iplSimulatorCommit(g_ipl_simulator);
	return true;
}

/*
KOORDINAT DUZENI. Steam Audio sag el, -Z ileri, +Y yukari. Bu oyunun dunyasi
ise x sag, y ILERI, z YUKARI. Asagidaki ahead/up legacy'nin kullandigiyla
BIREBIR ayni (legacy sound.cpp iplCalculateRelativeDirection cagrisi:
ahead = {sin(rot), cos(rot), 0}, up = {0,0,1}) -- tahmin edilmedi, oradan
alindi, cunku iki eklentinin ayni dunyada ayni yone bakmasi gerekiyor.
*/
static IPLCoordinateSpace3 ipl_space(float x, float y, float z, float rot_rad) {
	IPLCoordinateSpace3 cs{};
	cs.origin = IPLVector3{ x, y, z };
	cs.ahead = IPLVector3{ sinf(rot_rad), cosf(rot_rad), 0.0f };
	cs.up = IPLVector3{ 0.0f, 0.0f, 1.0f };
	/* right = ahead x up (sag el). Steam Audio bunu kendisi turetmiyor. */
	cs.right = IPLVector3{ cs.ahead.y * cs.up.z - cs.ahead.z * cs.up.y,
	                       cs.ahead.z * cs.up.x - cs.ahead.x * cs.up.z,
	                       cs.ahead.x * cs.up.y - cs.ahead.y * cs.up.x };
	return cs;
}

static bool ipl_source_ensure(IPLSource& src) {
	if (src) return true;
	if (!ipl_simulator_ensure()) return false;
	IPLSourceSettings ss{};
	ss.flags = IPL_SIMULATIONFLAGS_DIRECT;
	if (iplSourceCreate(g_ipl_simulator, &ss, &src) != IPL_STATUS_SUCCESS) { src = nullptr; return false; }
	iplSourceAdd(src, g_ipl_simulator);
	/* Kaynak eklemek cozucunun listesini degistiriyor, yani commit sart --
	yoksa yeni kaynak bir sonraki geometri degisikligine kadar hic
	simule edilmez ve sessizce kuru kalir. */
	iplSimulatorCommit(g_ipl_simulator);
	return true;
}

static void ipl_source_drop(IPLSource& src) {
	if (!src) return;
	if (g_ipl_simulator) {
		iplSourceRemove(src, g_ipl_simulator);
		iplSimulatorCommit(g_ipl_simulator);
	}
	iplSourceRelease(&src);
	src = nullptr;
}

/* Kaynagin simulasyon girdileri. Bayraklar king_environment.h'nin ELLE yaptigi
dort isin tam karsiligi: mesafe sonumlemesi, hava emilimi, okluzyon ve
transmission. */
static void ipl_source_set_inputs(IPLSource src, float sx, float sy, float sz) {
	if (!src) return;
	IPLSimulationInputs in{};
	in.flags = IPL_SIMULATIONFLAGS_DIRECT;
	in.directFlags = (IPLDirectSimulationFlags)(IPL_DIRECTSIMULATIONFLAGS_DISTANCEATTENUATION
		| IPL_DIRECTSIMULATIONFLAGS_AIRABSORPTION
		| IPL_DIRECTSIMULATIONFLAGS_OCCLUSION
		| IPL_DIRECTSIMULATIONFLAGS_TRANSMISSION);
	in.source = ipl_space(sx, sy, sz, 0.0f);
	/* VOLUMETRIC degil RAYCAST: volumetric kaynagi bir kureyle ornekliyor ve
	okluzyonu kismi veriyor, bu da duvar kenarinda YUMUSAK gecis demek. Kulaga
	daha iyi gelebilir ama once ELLE yazilan davranisin karsiligini kurmak
	gerekiyor; kenar yumusatmasi ayri bir karar ve ayri bir olcum. */
	in.occlusionType = IPL_OCCLUSIONTYPE_RAYCAST;
	in.numTransmissionRays = 2;
	iplSourceSetInputs(src, IPL_SIMULATIONFLAGS_DIRECT, &in);
}

/* Kare basina BIR kez (king_system_update). Dinleyici cozucuye PAYLASILAN
girdi olarak gidiyor, kaynak basina degil -- Steam Audio'nun modeli boyle ve
her kaynakta tekrar yazmak ayni degeri N kez yazmak olurdu. */
static void ipl_run_direct(float lx, float ly, float lz, float rot_rad) {
	if (!g_ipl_simulator) return;
	IPLSimulationSharedInputs si{};
	si.listener = ipl_space(lx, ly, lz, rot_rad);
	iplSimulatorSetSharedInputs(g_ipl_simulator, IPL_SIMULATIONFLAGS_DIRECT, &si);
	iplSimulatorRunDirect(g_ipl_simulator);
}
