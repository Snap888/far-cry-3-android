# Far Cry 3 — Nativer Android-ARM64-Port

*Auch auf [Englisch (English)](README.md) verfügbar.*

Nativer **Clean-Room-ARM64-Android-Port** von **Far Cry 3** (PC Win32 DirectX 9, Dunia Engine 2) — ganz ohne Wine, Box64 oder PC-Emulator.

Die x86-32-Binaries (`farcry3.exe`, `FC3.dll`, `binkw32.dll`, `systemdetection.dll`) laufen nativ auf ARM64 über unseren Clean-Room-Rust/Cranelift-**Lazy-JIT** (mit persistentem On-Device-Code-Cache) oder optional per **Self-Build-AOT**-Kompilierung — mit eigener Win32-Runtime (`MSVCR100` / `MSVCP100` / Win32 Fibers / Winsock2-Loopback / lokalem Uplay-R1-Save-Shim), Direct3D 9 → **DXVK 1.9.2b** → Vulkan (inkl. integriertem Mesa Turnip & Custom-Treiber-Import) sowie **XAudio2.7 + DirectSound 8 → AAudio** (48 kHz Stereo).

> **Rechtlicher Hinweis (Clean-Room):** Dieses Repository und alle vorgefertigten APKs enthalten **keinerlei** urheberrechtlich geschützte Spieldateien, Assets, Binaries oder gelifteten Spielcode. Du benötigst deine eigene legal erworbene PC-Version von Far Cry 3 (DirectX-9-Build).

---

## Verifiziert auf echter Hardware (Samsung Galaxy Tab S8 Ultra · Adreno 730 · Android 16)

| Launcher (SD-Karten-Erkennung) | Hauptmenü & lokaler Uplay-Spielstand |
| :---: | :---: |
| ![Launcher](docs/images/launcher.jpg) | ![Hauptmenü](docs/images/main-menu.jpg) |

| Echtzeit-3D — Vaas Montenegro (1280×720, Turnip) | Spielbare 3D-Lagerflucht (32–40 FPS) |
| :---: | :---: |
| ![Vaas 3D](docs/images/gameplay-vaas.jpg) | ![Spielbare Lagerflucht](docs/images/gameplay-camp.jpg) |

- **Getestete Hardware:** Samsung Galaxy Tab S8 Ultra (Snapdragon 8 Gen 1, Adreno 730, Android 16)
- **Performance (Lazy JIT, 1280×720):** **32–40 FPS** im echten 3D-Gameplay (Vaas-Käfig & Flucht aus dem Lager auf Rook Islands), **57–60 FPS** in Bink-Videos, **~1,13 GB RSS**, 0 Abstürze
- **Vulkan-Treiber:** `Auto (Turnip)` aktiviert auf Qualcomm Adreno 6xx/7xx automatisch das gebündelte **Mesa Turnip** (behebt Tiled-RT-/HDR-Bloom-Artefakte des Qualcomm-Systemtreibers) und nutzt auf Adreno 8xx & Mali den Systemtreiber — zusätzlich ist der Import eigener **Custom-Vulkan-Treiber** (`.zip` Adrenotools oder `.so`) möglich
- **Audio:** Natives **XAudio2.7** (Dunia-2-/Wwise-In-Game-Sound, Musik & Stimmen) + **DirectSound 8** (Bink-Videos) über **48 kHz Stereo-AAudio**
- **Steuerung:** Nativer XInput-Controller-Support + mehrsprachiges Touch-Overlay (blendet bei echtem Gamepad automatisch aus; Touch-Kamera & linker Stick im 3D-Gameplay verifiziert)
- **Zugängliche Spielstände:** Lokal unter `Android/media/ch.plum.fc3recomp/saves/` (inkl. `.nomedia`) — bleibt bei Updates erhalten und lässt sich einfach sichern

---

## Option 1: Vorgefertigte Lazy-JIT-APK installieren (Empfohlen)

1. Lade **`FarCry3-Android-0.1.0-lazy.apk`** aus den [GitHub Releases](https://github.com/zwaetschge/far-cry-3-android/releases) herunter (Prüfsumme in `SHA256SUMS.txt`).
2. Installiere die APK auf deinem ARM64-Android-Gerät (Android 10 / API 29+).
3. Kopiere deinen eigenen **Far-Cry-3-PC-Ordner** (`bin/` + `data_win32/`) aufs Gerät oder die SD-Karte, oder importiere ihn direkt im Launcher (Ordner, ZIP/ZIP64 oder automatische Erkennung unter `Android/data/ch.plum.fc3recomp/files/FarCry3/`).
4. Auf **Spielen** tippen! Beim ersten Start kompiliert der Lazy-JIT aktive Funktionen on-demand und speichert sie im Cache, sodass spätere Starts in wenigen Sekunden erfolgen.

### Benötigte Spieldateien (PC DirectX-9-Version)
- `bin/farcry3.exe`
- `bin/FC3.dll`
- `bin/binkw32.dll`
- `bin/systemdetection.dll`
- `data_win32/common.dat` (+ `.fat`, `fc3_main.dat/.fat`, `sound*.dat/.fat`, `worlds/` usw.)

---

## Option 2: Self-Build-AOT-APK selbst bauen (Maximale CPU-Performance)

Für maximale CPU-Leistung ohne JIT-Aufwärmphase kannst du lokal per Docker aus deiner eigenen PC-Kopie eine AOT-APK kompilieren:

```bash
./build.sh "/pfad/zu/Far Cry 3"
# oder direkt aus einem ZIP-Archiv:
./build.sh "/pfad/zu/FarCry3.zip"
```

Das Skript kompiliert die Spiel-Binaries lokal im Docker-Container (`build/Dockerfile`) zu einem ARM64-AOT-Bundle (mit Lazy-JIT-Fallback) und erzeugt eine signierte, 16-KiB-ausgerichtete APK unter `out/`.

---

## Einstellungen, Treiber & Diagnose

- **Sprachen:** Englisch, Deutsch, Französisch, Italienisch und Spanisch (automatisch nach Android-Systemsprache).
- **Vulkan-Treiber:** `Auto (Turnip)`, `Turnip`, `System` oder `Benutzerdefiniert` (Import beliebiger Adrenotools-`.zip`- oder arm64-`.so`-Treiber über den Android-Dateiauswahldialog).
- **1-Tap-Log-Export:** In den Einstellungen lässt sich das vollständige Protokoll inkl. Diagnose-Header (Gerät, GPU, aktiver Vulkan-Treiber, Einstellungen, JIT-Version) kopieren oder als Datei für GitHub-Issues exportieren.
- **Spielstände:** `Android/media/ch.plum.fc3recomp/saves/slot_*.sav` (lokale Uplay-R1-Save-Emulation ohne Online-Konto).

---

## Lizenz & Hinweise

- Eigener Code in diesem Repository: siehe [LICENSE](LICENSE).
- Drittanbieter-Komponenten (DXVK Native, pcrecomp-Header, Cranelift, iced-x86, libadrenotools, Mesa Turnip): siehe [THIRD_PARTY_NOTICES.md](THIRD_PARTY_NOTICES.md).
- *Far Cry 3* und *Dunia Engine* sind Marken von Ubisoft Entertainment. Dies ist ein unabhängiges, inoffizielles Clean-Room-Kompatibilitätsprojekt.
