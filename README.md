# tg eklentileri (NVGT)

tg'nin kullandığı NVGT C++ eklentilerinin kaynağı ve derleme bağımlılıkları.
Klasörler `nvgt/plugin/` içine atılıp derlenir.

## İçerik

| Klasör | Ne |
|---|---|
| `king_audio_engine/` | Ses motoru kaynağı: FMOD + Steam Audio (HRTF) + Opus. Opus kaynaktan statik derleniyor, FMOD header'ları `fmod/` içinde bundled. |
| `map_system/` | Harita/karo sistemi eklentisi (`map_system.cpp` + `_SConscript`). |
| `king_audio/` | king_audio_engine'in yardım paketi: EN/TR kılavuzlar (md + html), `demo/`, `tests/`, `licenses/` ve derlenmiş `lib/` (fmod.dll, phonon.dll, king_audio_engine.dll). |
| `deps/lib/` | Derleme için link kütüphaneleri: `fmod_vc.lib`, `phonon.lib`. |
| `deps/dll/` | `fmodstudio.dll` (diğer çalışma zamanı DLL'leri `king_audio/lib/` içinde). |

`king_audio/sound_pool.nvgt` tg'de kullanılan güncel sürümle eşitlendi.

## Derleme

1. NVGT kaynağını kur (https://nvgt.dev)
2. `king_audio_engine/` ve `map_system/` klasörlerini `nvgt/plugin/` içine kopyala
3. `_SConscript` şunları NVGT ağacında arıyor:
   - `FMOD Studio API Windows/api/core/lib/x64/` → `fmod_vc.lib` (`deps/lib/` içinde var)
   - `phonon` lib → `nvgt/lib/` (`deps/lib/` içinde var)
   - `ASAddon/plugin/scriptarray.cpp` ve `src/nvgt_plugin.h` → NVGT'nin kendi ağacı
4. `scons` ile derle

## DLL dağıtımı — ATLAMA

Derlenen DLL **tüm** konumlara kopyalanmalı, yoksa "derlenmiyor" ya da
"Unable to load map_system" hatası alınır:

- `C:\nvgt\lib\` — `.nvgt` betikleri eklentiyi buradan arar
- `tg/client/lib/` — derlenmiş `.exe` **yanındaki** lib'den arar

İkisi farklı yollar olduğu için biri güncellenip diğeri atlanınca hata
kaynağı görünmez olur.

## Lisans

FMOD ve Steam Audio ikilileri kendi lisanslarına tabidir; ayrıntılar
`king_audio/licenses/` ve `king_audio/LICENSE.md` içinde. Bu depo bu yüzden
private tutuluyor.
