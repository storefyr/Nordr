# Nordr

**Kompasdiagnostik til Jolla Phone 2026** (Sailfish OS 5.x, aarch64, Wayland).

Nordr er *ikke* en kompas-app. Det er et diagnostikværktøj (`nordr-kompas-diag`,
CLI, ingen GUI), der viser præcis, hvad magnetometeret på enheden leverer —
og hvorfor et kompas kan drive, pege forkert eller mangle helt. Lavet fordi
kompasset i [Fastgrundr](https://github.com/storefyr/Fastgrundr) ikke kunne
 bringes pålideligt på plads der: her får man i stedet alle rå fakta på bordet.

## Hvad den viser

- **`scan`** — komplet inventar af alle kompas-veje på enheden:
  - miljø: uid, sailjail, systembus-socket, `/dev/input`, `/sys/bus/iio`
  - **sensord over system-D-Bus**: alle bus-navne med "sensor", manager-objektet,
    ALLE sensor-noder, deres Introspect-XML (metoder/signaler/properties) og
    `Properties.GetAll` på magnetometer/compas-noder — så man kan se præcis
    hvilke properties (`magneticField`, `rawxyz`, `xyz`, kalibreringsniveau...)
    der findes
  - **IIO/sysfs**: alle `iio:device*` med `in_mag_{x,y,z}_raw` — name, scale,
    offset, sampling_frequency og én rå læsning
  - **evdev**: alle `/dev/input/event*` med navn og ABS_X/Y/Z-kapacitet
    (magnetometer-agtige markeres)
  - konklusion: hvilke kilder der ser ud til at virke, i prioriteret rækkefølge
- **`live`** — streamer rå kompas-data med afledte mål, 10 linjer/s som standard:
  - rå `x y z` (kilde-enheder), feltstyrke `|B|`, målt `hz`, afvigelse fra løbende
    gennemsnit (`dev` — afslører metal/forstyrrelser i nærheden)
  - heading i alle fire nål-konventioner (`h0..h3`: `atan2(x,y)`, `atan2(-x,y)`,
    `atan2(y,x)`, `atan2(-y,x)`) plus `NORDR_HEADING_OFFSET` — så man direkte kan
    se hvilken konvention/offset der passer på denne enhed
  - tilt-kompenseret heading (`tilt`, `tv=1` når gyldig) når en accel-kilde også
    flyder — vektor-projektion på horisontalplanet, robust ved alle vinkler
  - løbende `min`/`max` pr. akse — viser clipping og hårdjern-offset direkte
- **`calibrate`** — samler prøver mens du bevæger telefonen i et 8-tal, fitter en
  kugle (mindste kvadrater): `center` = hårdjern-offset, `radius` = feltstyrke,
  `rms` = residual. Udskriver også vejledning til nål-kalibrering
  (`NORDR_HEADING_OFFSET`).
- **`selftest`** — syntetiske scenarier uden hardware (heading-konventioner,
  tilt-kompensation incl. rullet 30°, kugle-fit, fil-replay, graceful degradation
  uden systembus). Kører også under qemu i CI: `[nordr-selftest] OK scenarier=7/7`.

## Brug på enheden

```sh
# Én kommando i telefonens terminal (installerer seneste release-RPM og kører
# diagnostikken med det samme — ingen videre indtastning nødvendig):
curl -fsSL https://raw.githubusercontent.com/storefyr/Nordr/main/scripts/install.sh | sh
```

Efter install ligger der et ikon **"Nordr kompasdiagnostik"** i app-rækken
(`packaging/nordr-kompas-diag.desktop` → `nordr-kompas-diag-gui`): et klik kører
`rapport` (selftest + scan + live + kalibrering) i et SDL2-vindue
(software-renderet, wl_shm — samme vej som Fastgrundr, ingen GPU) og viser den
kompakte rapport på skærmen; tap lukker. Ingen terminal eller manuel
kommandoindtastning nødvendig. (lipstick understøtter ikke `Terminal=true`,
derfor en rigtig GUI.)

```sh
# Installationen kører `devel-su rpm -Uvh --replacepkgs` (pkcon's polkit-auth
# virker ikke i scripts) og verificerer bagefter med `rpm -q` — ved fejl står
# der en manuel fallback-kommando.

nordr-kompas-diag rapport                                 # kompakt rapport (fulde logs i /tmp)
nordr-kompas-diag scan                                    # hvad findes der?
nordr-kompas-diag scan --log /tmp/nordr-scan-rapport.txt  # gem også rapporten i en fil
nordr-kompas-diag live --source auto --duration 15        # rå data, auto-kilde
nordr-kompas-diag live --source sensord --duration 15     # kun sensord
nordr-kompas-diag live --source iio --duration 15         # kun IIO
nordr-kompas-diag live --source evdev --device /dev/input/event3 --duration 15
nordr-kompas-diag live --source auto --offset 270 --log /tmp/nordr-live.log --duration 30
nordr-kompas-diag calibrate --source auto --duration 20   # bevæg i 8-tal mens den kører
nordr-kompas-diag selftest                                # syntetisk, ingen hardware
```

Kilde-rækkefølge for `auto`: **sensord (system-D-Bus) → IIO/sysfs → evdev**.
`--accel-source auto|sensord|iio|file:STI|none` styrer tyngdekraften til
tilt-kompensation (default `auto`). `NORDR_HEADING_OFFSET` (grader) lægges til
alle headings; `NORDR_IIO_ROOT` kan pege på et andet iio-træ (test).

Typisk arbejdsgang: kør `scan`, find ud af hvilken kilde der leverer data; kør
`live` og peg toppen mod magnetisk nord; læs `h0`; sæt
`NORDR_HEADING_OFFSET = (360 - h0) mod 360`. Kør `calibrate` for at måle
hårdjern-offset. Så ved du præcis, hvad kompasset kan — og hvad der skal
kalibreres pr. enhed.

## On-device røgtest (kopier-venlig rapport)

```sh
curl -fsSL https://raw.githubusercontent.com/storefyr/Nordr/main/scripts/on-device-check.sh | sh
```

Installerer seneste RPM og kører selftest + scan + live fra auto/sensord/iio +
kalibrering, derefter en PASS/FAIL-rapport mellem `=== KOPIÉR FRA HER ===` /
`=== KOPIÉR TIL HER ===` (gemmes også i `/tmp/nordr-rapport.txt`; fuld logs i
`/tmp/nordr-*.log`). Kopiér rapporten ind i en issue/PR, så vi kan se præcis
hvad sensord/IIO/evdev leverer på din Jolla Phone 2026.

## Arkitektur

- C++17, **ingen eksterne afhængigheder**: `libdbus-1.so.3` dlopen'es ved
  køretid, så der er ingen link-afhængighed.
- Al D-Bus-kode (sensord) kører i en **isoleret child-proces**, der skriver
  parse'de prøver/rapport på et pipe — et crash eller hæng i D-Bus-koden kan
  aldrig crashe eller fryse værktøjet. Scan kører i en `runGuarded`-child med
  timeout; live poller desuden sensord's data-properties ved 50 Hz som fallback,
  så signaler der ikke kan parses aldrig kan fryse strømmen.
- IIO/evdev-probe og åbning sker ligeledes i bevogtede children (timeout →
  SIGKILL + høst, ingen zombier); `open()` overføres via `SCM_RIGHTS`.
- sensord opdages robustt: `NameHasOwner`/`ListNames` → manager via Introspect
  (`/SensorManager` eller `/`) → sensor-node ved navn-match → `loadPlugin` /
  `requestSensor(id, pid)` → `start` med signatur-kandidater → data-signal
  fundet via Introspect. `magneticField` leverer typisk
  `(ts, kalibreringsniveau, rå-trekant, kalibreret-trekant)` — de sidste tre
  vælges som x/y/z, timestamps (|v|>1e6) droppes altid.
- Alle kilder fejler *pænt* (returnerer false) når de ikke er tilgængelige —
  se `selftest` scenarie "graceful-degradation".

## Build

```sh
# Native (udviklingsmaskine):
cmake -S . -B build-native && cmake --build build-native
./build-native/nordr-kompas-diag selftest     # "[nordr-selftest] OK scenarier=7/7"

# Cross til aarch64 uden Sailfish SDK (Debian/Ubuntu/CI):
RPM_BUILD_CMAKE_ARGS="-DCMAKE_TOOLCHAIN_FILE=$PWD/cmake/aarch64-cross.toolchain.cmake" \
  ./tools/build_rpm.sh                          # version læses fra rpm/nordr.spec

# Med Sailfish SDK:
./tools/build_rpm.sh 0.1.15 SailfishOS-latest-aarch64
```

CI (`.github/workflows/build-rpm.yml`) gør det samme automatisk ved hver
push/PR til `main`: bygger aarch64-RPM, validerer (Architecture: aarch64,
AArch64-ELF, `/usr/bin/nordr-kompas-diag`), kører selftesten under
`qemu-aarch64`, og publicerer ved push til `main` RPM'en på GitHub-releasen
`latest` — som `scripts/install.sh` henter on-device.

## Repository-struktur

- `src/` — `main.cpp` (CLI), `scan.cpp` (inventar), `live.cpp` (live/calibrate),
  `sensord.cpp` (D-Bus i isoleret child), `iio.cpp`, `evdev.cpp`, `source.cpp`
  (fil-replay), `diag.cpp` (heading/tilt/kugle-fit/selftest), `guard.cpp`
  (bevogtede children), `common.hpp`
- `rpm/nordr.spec` — RPM-spec; `tools/build_rpm.sh` — bygger aarch64-RPM
- `scripts/install.sh` — on-device install (én kommando)
- `scripts/on-device-check.sh` — on-device røgtest med kopier-venlig rapport
- `cmake/aarch64-cross.toolchain.cmake` — cross-toolchain til CI
- `.github/workflows/build-rpm.yml` — CI: byg + valider + qemu-selftest + release

## Licens

GPLv3 — se [LICENSE](LICENSE).
