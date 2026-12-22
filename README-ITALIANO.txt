FormantStretch - stretcher stile UTAU per FL Studio (nativo)

Carica la chromatic: ogni slice va su un tasto (First slice MIDI note).
Mentre tieni la nota, la parte iniziale suona originale, poi la zona blu viene
stretchata con l'algoritmo di FormantSlide: un solo passaggio in avanti, senza
loop, lungo quanto serve perche la nota (finale compreso) duri come in piano roll.
Suonando dal vivo la durata non si conosce: la zona scorre alla velocita data da
STRETCH e, arrivata in fondo, resta ferma su quel punto finche tieni il tasto.

- Maniglie blu: inizio/fine della zona di stretch di quello slice.
- Copy zone to all slices: copia la zona dello slice selezionato su tutti.
  Zona iniziale: 40% - 80%. Ricaricare il WAV o cambiare slicer la azzera.
- STRETCH: solo dal vivo, quanto lentamente viene percorsa la zona (default 4x).
- PITCH: velocita del sampler, come prima.
- Play ending on release: al rilascio suona il resto dello slice dopo la zona.
  Disattivato: la nota sfuma in 20 ms.
- Le modifiche alla zona valgono dalla nota successiva.

Non ci sono slide: le slide note e il pitch per nota di FL sono ignorati.

DSP: StretchVoice usa le stesse funzioni di lettura, ricampionamento,
allineamento e crossfade di SlideVoice. Unica differenza: nella zona stretchata
non vengono reinseriti gli attacchi rilevati, per evitare che si ripetano.

Build (x64, MSVC, CMake >= 3.24):
  cmake --fresh -S . -B build -G "Visual Studio 17 2022" -A x64
  cmake --build build --config Release --target FormantStretchNative --parallel 2
Oppure GitHub Actions > Run workflow (come FormantSlide).
La DLL e' build/Release/FormantStretch_x64.dll: mettila in
  FL Studio/Plugins/Fruity/Generators/FormantStretch/
insieme a THIRD_PARTY_LICENSES.txt.
Non pubblicare la cartella SDK/.
