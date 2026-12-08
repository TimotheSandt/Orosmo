# audio

Rôle : produire le son (lecture de fichiers, mixage, volumes, placement autour de l'auditeur, étouffement par des
obstacles) et le jouer sur la carte son. Archive `libaudio.a`, namespace `orosmo::audio`. Niveau 1 de
`tools/layers.json` (à côté de `platform`, donc sous `app`) : ne dépend que de `core`. Choix à confirmer : `docs/QUESTIONS.md` A103.

| En-tête | API publique |
| --- | --- |
| `clip.hpp` | `Clip` (échantillons à 48 kHz, 1 ou 2 canaux), `decodeClip`, `loadClip` : WAV, FLAC, MP3 (miniaudio), Ogg Vorbis (stb_vorbis) |
| `mixer.hpp` | `Mixer` : `play(clip, PlayDesc)`, arrêt, pause, fondus, volumes (`Mix` : Master, Music, Effects, Voice ; catégories ; propriétaire ; son), position et auditeur, `Occlusion`, `render` (échantillons stéréo) et `advance` (sans carte son) ; appelable de tout fil |
| `device.hpp` | `Device::open(mixer)` : la carte son (miniaudio) ; erreur s'il n'y en a pas |
| `occlusion.hpp` | `Occluder` (boîte, ellipsoïde, maillage), `crosses`, `occlusionBetween` (5 rayons), `OcclusionWorker` (fil à part, 30 calculs par seconde au plus, sur une copie des positions) |

Dépendances tierces : **miniaudio** 0.11.26 (vcpkg, au choix domaine public Unlicense ou MIT-0), **stb_vorbis** (stb, déjà
présent ; domaine public ou MIT). Aucune bibliothèque de plus à lier : miniaudio charge à l'exécution ALSA / PulseAudio,
CoreAudio ou WASAPI.

```cpp
auto mixer = std::make_shared<orosmo::audio::Mixer>();
auto clip = orosmo::audio::loadClip("saut.wav");               // core::Result
auto device = orosmo::audio::Device::open(mixer);              // core::Result : pas de carte son = erreur
if (clip) mixer->play(*clip, {.position = orosmo::core::DVec3(3, 0, 0)});
```

La façade des jeux (`playSound`, `setAcoustic`...) est dans `app` : `include/orosmo/app/simple_audio.hpp`,
`src/app/simple_audio.cpp`. Tests : `tests/audio/` (sur les échantillons produits, sans carte son) et
`tests/app/simple_sound_tests.cpp`. Limites : `docs/GAPS.md` G640 à G645.
