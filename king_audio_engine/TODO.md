# King Audio Engine - Kalan Eksikler

Legacy sound ile karsilastirildiginda henuz implement edilmemis ozellikler.

## 1. Input Device (Mikrofon) — Dusuk Karmasiklik

FMOD API'leri:
- `FMOD_System_GetRecordNumDrivers(g_system, &count, &connectedCount)`
- `FMOD_System_GetRecordDriverInfo(g_system, id, name, namelen, guid, systemrate, speakermode, speakermodechannels, state)`
- `FMOD_System_RecordStart(g_system, id, sound, loop)`
- `FMOD_System_RecordStop(g_system, id)`

Kayit edilecek AngelScript fonksiyonlari:
```
uint get_sound_input_device() property
void set_sound_input_device(uint) property
uint get_sound_input_device_count() property
string[]@ get_sound_input_devices() property
```

Not: get_output_devices ile ayni CScriptArray pattern'i kullanilacak. king_init() cagrisi gerekli.

## 2. Mixer add/remove — Dusuk Karmasiklik

Legacy'de vardi, king_mixer'da C++ tarafinda set_mixer() var ama dogrudan add/remove yok.

Implement edilecek king_mixer metodlari:
```cpp
bool add_mixer(king_mixer* m)    // FMOD_ChannelGroup_AddGroup(group, m->group, false, nullptr)
bool remove_mixer(king_mixer* m) // FMOD_ChannelGroup_AddGroup ile master'a geri bagla
bool add_sound(king_sound* s)    // FMOD_Channel_SetChannelGroup(s->channel, group)
bool remove_sound(king_sound* s) // FMOD_Channel_SetChannelGroup(s->channel, master_group)
```

Kayit:
```
engine->RegisterObjectMethod("mixer", "bool add_mixer(mixer@)", ...)
engine->RegisterObjectMethod("mixer", "bool remove_mixer(mixer@)", ...)
engine->RegisterObjectMethod("mixer", "bool add_sound(sound@)", ...)
engine->RegisterObjectMethod("mixer", "bool remove_sound(sound@)", ...)
```

## 3. Impulse Response / Convolver — Orta Karmasiklik

Legacy'de mixer uzerinde convolution reverb vardi.

FMOD yaklasimi:
- `FMOD_DSP_TYPE_CONVOLUTIONREVERB` DSP olustur
- IR dosyasini FMOD_Sound olarak yukle
- DSP parametresi olarak IR'yi ata: `FMOD_DSP_CONVOLUTION_REVERB_PARAM_IR`
- Dry/Wet: `FMOD_DSP_CONVOLUTION_REVERB_PARAM_DRY`, `FMOD_DSP_CONVOLUTION_REVERB_PARAM_WET`

king_mixer'a eklenecek:
```cpp
bool set_impulse_response(const std::string& ir_path, float dry, float wet) {
    if (!group || !g_system) return false;
    // Mevcut convolver DSP varsa kaldir
    // IR dosyasini FMOD_Sound olarak yukle
    // FMOD_DSP_TYPE_CONVOLUTIONREVERB olustur
    // IR'yi DSP'ye ata, dry/wet ayarla
    // FMOD_ChannelGroup_AddDSP ile bagla
}
```

Member olarak `FMOD_DSP* convolver_dsp` ve `FMOD_SOUND* ir_sound` eklenecek.

## 4. sound_environment — Yuksek Karmasiklik

Steam Audio (Phonon) ile fiziksel akustik simulasyon. Legacy'de vardi.

Gerekli yapilar:
- `sound_environment` sinifi
- Material tanimlari (absorpsiyon, yansima katsayilari)
- Geometri kutulari (add_box ile mekan tanimlama)
- IPLSimulator ile yansima/reverb hesaplama
- Per-sound veya per-mixer efekt uygulama

Phonon API'leri:
- `iplSceneCreate`, `iplStaticMeshCreate` — geometri
- `iplSimulatorCreate`, `iplSimulatorRunReflections` — simulasyon
- `iplSourceCreate`, `iplSourceSetInputs` — kaynak pozisyonlari

Bu en buyuk is — legacy_sound/sound.cpp'deki sound_environment sinifi referans alinabilir.

---

## Tamamlanan Ozellikler (Bu Oturumda)

- [x] DSP efekt bug'i duzeltildi (set_fx + load sirasi, null target destegi)
- [x] Mixer pan (get/set/slide + is_pan_sliding + is_sliding)
- [x] Mixer HRTF (attach/detach/update + set_position + set_hrtf)
- [x] sound::set_length (FMOD DSP clock ile zamanlanmis durdurma)
- [x] Global listener (set_listener + listener_x/y/z/rotation property)
- [x] Cihaz listesi (sound_output_devices property + auto king_init)
- [x] Callback sistemi — gerek yok (push_memory + king_pack + king_virtual_pack karsilar)
- [x] Rotation bug duzeltildi — sound_pool'a derece yerine radyan gidiyordu (cift donusum)
  - sound_pool.nvgt: negatif normalizasyon 2π → 360 olarak duzeltildi
  - Tum oyun kodlarinda calculate_theta(facing) → facing olarak degistirildi (sound_pool kendisi radyana cevirir)
