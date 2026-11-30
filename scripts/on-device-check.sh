#!/bin/sh
# ============================================================================
# Nordr — on-device røgtest på Jolla Phone 2026 (kompasdiagnostik).
#
# Henter seneste release-RPM, installerer den, kører selftest + scan + live
# fra hver kilde + kalibrering, analyserer loggene og udskriver en
# kopier-venlig PASS/FAIL-rapport mellem markørerne.
#
# ÉN kommandolinje i telefonens terminal (pipe-formen virker, fordi scriptet
# re-exec'er sig selv med stdin fra /dev/tty, så devel-su stadig kan spørge
# om kodeord):
#   curl -fsSL https://raw.githubusercontent.com/storefyr/Nordr/main/scripts/on-device-check.sh | sh
# Alternativt to trin (samme resultat):
#   curl -fsSL https://raw.githubusercontent.com/storefyr/Nordr/main/scripts/on-device-check.sh -o /tmp/nordr-check.sh && sh /tmp/nordr-check.sh
#
# Valgfrit argument = ønsket version (f.eks. "0.1.0") eller release-nr (f.eks. "1"):
#   curl -fsSL .../scripts/on-device-check.sh | sh -s -- 0.1.0
# Kørselstider kan justeres via miljøvariabler: LIVE_SECS (default 3),
# CAL_SECS (default 3) — 3 s rækker ved ~9 Hz sensord-rate (≥10 prøver).
# ============================================================================
set -u

# Ingen core dumps (de fylder /tmp på telefonen) — jf. Kubbi/M-lmfeida-erfaring.
ulimit -c 0 2>/dev/null || true

REPO="storefyr/Nordr"
BRANCH="${NORDR_BRANCH:-main}"
API="https://api.github.com/repos/${REPO}/releases/latest"
PKG="nordr"
BIN="/usr/bin/nordr-kompas-diag"
TMP="${TMPDIR:-/tmp}/${PKG}-latest.aarch64.rpm"
RAPPORT="/tmp/nordr-rapport.txt"
LIVE_SECS="${LIVE_SECS:-3}"
CAL_SECS="${CAL_SECS:-3}"
SELF_URL="${NORDR_SELF_URL:-https://raw.githubusercontent.com/${REPO}/${BRANCH}/scripts/on-device-check.sh}"

ST_LOG="/tmp/nordr-selftest.log"
SCAN_LOG="/tmp/nordr-scan.log"
LIVE_AUTO_LOG="/tmp/nordr-live-auto.log"
LIVE_SENSORD_LOG="/tmp/nordr-live-sensord.log"
LIVE_IIO_LOG="/tmp/nordr-live-iio.log"
CAL_LOG="/tmp/nordr-calibrate.log"

fetch() {
    url="$1"
    out="${2:-}"
    if command -v curl >/dev/null 2>&1; then
        if [ -n "$out" ]; then curl -fsSL "$url" -o "$out"; else curl -fsSL "$url"; fi
    elif command -v wget >/dev/null 2>&1; then
        if [ -n "$out" ]; then wget -qO "$out" "$url"; else wget -qO- "$url"; fi
    else
        echo "Fejl: curl eller wget kræves" >&2
        return 1
    fi
}

# Bootstrap til én-linjes-kørsel (curl ... | sh): se scripts/install.sh.
if [ ! -t 0 ] && [ -z "${NORDR_REEXEC:-}" ]; then
    tmp="/tmp/$(basename "$SELF_URL")"
    ok=0
    if command -v curl >/dev/null 2>&1; then
        curl -fsSL "$SELF_URL" -o "$tmp" && ok=1
    fi
    if [ "$ok" -eq 0 ] && command -v wget >/dev/null 2>&1; then
        wget -qO "$tmp" "$SELF_URL" && ok=1
    fi
    if [ "$ok" -eq 1 ] && [ -s "$tmp" ]; then
        NORDR_REEXEC=1
        if sh -c 'exec < /dev/tty' 2>/dev/null; then
            exec sh "$tmp" "$@" < /dev/tty
        else
            exec sh "$tmp" "$@"
        fi
    fi
    echo "Advarsel: kører uden terminal på stdin — devel-su kan muligvis ikke spørge om kodeord." >&2
    echo "Tip: brug to-trins-formen:  curl -fsSL $SELF_URL -o $tmp && sh $tmp" >&2
fi

# Kør BIN med --duration S i baggrunden og stop efter S+4s (SFOS har ingen
# `timeout`, derfor baggrund + sleep + kill). Returnerer exit-koden.
run_dur() {
    bin="$1"; secs="$2"; logf="$3"; shift 3
    "$bin" "$@" --duration "$secs" > "$logf" 2>&1 &
    pid=$!
    i=0
    while [ "$i" -lt $((secs + 4)) ] && kill -0 "$pid" 2>/dev/null; do
        sleep 1
        i=$((i + 1))
    done
    if kill -0 "$pid" 2>/dev/null; then
        kill "$pid" 2>/dev/null
    fi
    wait "$pid" 2>/dev/null
    return $?
}

WANT="${1:-}"
if [ -n "$WANT" ]; then
    WANT=$(printf '%s' "$WANT" | sed -E 's/^v//')
    echo "Ønsker version: ${WANT} (venter indtil den findes; prøver hver 12. sekund)"
fi

echo "[1/6] Henter release-info for ${REPO} ..."
attempt=0
URL=""
while :; do
    attempt=$((attempt + 1))
    URL=""
    if JSON=$(fetch "$API"); then
        if [ -n "$WANT" ]; then
            case "$WANT" in
                *.*) PAT="${PKG}-${WANT}-[0-9]*\\.aarch64\\.rpm$" ;;
                *)   PAT="[-]${WANT}\\.aarch64\\.rpm$" ;;
            esac
            URL=$(printf '%s\n' "$JSON" | grep -oE '"browser_download_url": *"[^"]*aarch64\.rpm"' \
                | sed -E 's/^.*"([^"]*)"$/\1/' | grep -E "$PAT" | sort -V | tail -n 1)
        else
            URL=$(printf '%s\n' "$JSON" | grep -oE '"browser_download_url": *"[^"]*aarch64\.rpm"' \
                | sed -E 's/^.*"([^"]*)"$/\1/' | sort -V | tail -n 1)
        fi
    fi
    if [ -n "$URL" ]; then
        break
    fi
    if [ "$attempt" -ge 100 ]; then
        echo "Fejl: fandt ikke ${WANT:+version $WANT }efter 100 forsøg (~20 min)." >&2
        exit 1
    fi
    echo "Ikke klar endnu (forsøg ${attempt}) — prøver igen om 12s ..."
    sleep 12
done
NAME=${URL##*/}
echo "Seneste RPM: ${NAME}"

echo "[2/6] Downloader og installerer ${NAME} ..."
if ! fetch "$URL" "$TMP"; then
    echo "Fejl: download fejlede." >&2
    exit 1
fi
if command -v devel-su >/dev/null 2>&1; then
    # rpm først (pkcon's polkit-auth virker ikke i scripts); pkcon som fallback.
    install_ok=0
    if command -v rpm >/dev/null 2>&1; then
        if devel-su rpm -Uvh --replacepkgs "$TMP"; then
            install_ok=1
        else
            echo "rpm -Uvh fejlede (exit $?) — prøver pkcon ..." >&2
        fi
    fi
    if [ "$install_ok" -eq 0 ]; then
        rc=1
        attempt=0
        while [ "$attempt" -lt 2 ]; do
            if [ -c /dev/tty ]; then
                if devel-su pkcon install-local -y --allow-untrusted "$TMP" < /dev/tty; then rc=0; break; fi
            else
                if devel-su pkcon install-local -y --allow-untrusted "$TMP"; then rc=0; break; fi
            fi
            rc=$?
            attempt=$((attempt + 1))
            if [ "$rc" -ne 1 ]; then
                break
            fi
            echo "devel-su fejlede (exit 1) — prøv igen og tast kodeordet." >&2
        done
        [ "$rc" -eq 0 ] && install_ok=1
        [ "$install_ok" -eq 1 ] && echo "Installeret/opdateret: $(rpm -q "$PKG")" || echo "Advarsel: install returnerede exit $rc — verificerer med rpm -q nedenfor." >&2
    else
        echo "Installeret/opdateret: $(rpm -q "$PKG")"
    fi
else
    echo "Advarsel: devel-su ikke fundet — antager at pakken allerede er installeret." >&2
fi
# Strengt tjek: kør KUN videre hvis installeret version matcher den downloadede
# RPM (ellers ville rapporten kunne vise PASS med en forældet binær).
INSTALLED=$(rpm -q "$PKG" 2>/dev/null | sed -E "s/^${PKG}-//; s/\.aarch64\$//" || true)
WANTED_VER=$(printf '%s' "$NAME" | sed -E "s/^${PKG}-//; s/\.aarch64\.rpm\$//")
if [ "$INSTALLED" != "$WANTED_VER" ]; then
    echo "FEJL: installeret version ($INSTALLED) matcher ikke downloadet RPM ($WANTED_VER) — afbryder, så rapporten ikke bliver vildledende. Prøv igen (evt. tjek pkcon/devel-su)." >&2
    exit 1
fi

echo "[3/6] Selftest (syntetiske scenarier, ingen hardware) ..."
"$BIN" selftest > "$ST_LOG" 2>&1
ST_EXIT=$?

echo "[4/6] Scan (inventar af alle kompas-veje) ..."
"$BIN" scan > "$SCAN_LOG" 2>&1
SCAN_EXIT=$?

echo "[5/6] Live ${LIVE_SECS}s fra auto-kilde, derefter sensord og iio hver for sig ..."
run_dur "$BIN" "$LIVE_SECS" "$LIVE_AUTO_LOG" live --source auto --hz 10
AUTO_EXIT=$?
run_dur "$BIN" "$LIVE_SECS" "$LIVE_SENSORD_LOG" live --source sensord --hz 10
SENSORD_EXIT=$?
run_dur "$BIN" "$LIVE_SECS" "$LIVE_IIO_LOG" live --source iio --hz 10
IIO_EXIT=$?

echo "[6/6] Kalibrering ${CAL_SECS}s (bevæg telefonen rundt mens den kører!) ..."
run_dur "$BIN" "$CAL_SECS" "$CAL_LOG" calibrate --source auto
CAL_EXIT=$?

echo "Analyserer log ..."
st_ok=$(grep -c "nordr-selftest\] OK" "$ST_LOG" 2>/dev/null || true)
scan_lines=$(grep -c "nordr-scan\]" "$SCAN_LOG" 2>/dev/null || true)
scan_service=$(grep -m1 "service=" "$SCAN_LOG" 2>/dev/null || true)
scan_iio=$(grep -c "iio: /sys.*in_mag" "$SCAN_LOG" 2>/dev/null || true)
scan_mag_node=$(grep -ci "magnetometer" "$SCAN_LOG" 2>/dev/null || true)
a_kilde=$(grep -m1 "kilde=" "$LIVE_AUTO_LOG" 2>/dev/null | sed -E 's/.*kilde=([a-z]+).*/\1/' || true)
a_samples=$(grep -c "^\[live\]" "$LIVE_AUTO_LOG" 2>/dev/null || true)
a_B=$(sed -n 's/.*B_middel=\([-0-9.e+]*\).*/\1/p' "$LIVE_AUTO_LOG" 2>/dev/null | tail -n 1)
s_kilde=$(grep -m1 "kilde=" "$LIVE_SENSORD_LOG" 2>/dev/null | sed -E 's/.*kilde=([a-z]+).*/\1/' || true)
s_samples=$(grep -c "^\[live\]" "$LIVE_SENSORD_LOG" 2>/dev/null || true)
i_kilde=$(grep -m1 "kilde=" "$LIVE_IIO_LOG" 2>/dev/null | sed -E 's/.*kilde=([a-z]+).*/\1/' || true)
i_samples=$(grep -c "^\[live\]" "$LIVE_IIO_LOG" 2>/dev/null || true)
cal_fit=$(grep -c "kugle-fit OK" "$CAL_LOG" 2>/dev/null || true)
cal_center=$(sed -n 's/.*kugle-fit OK: center=(\([^)]*\)).*/\1/p' "$CAL_LOG" 2>/dev/null | tail -n 1)

s1="OK ($INSTALLED)"; [ "$INSTALLED" = "$WANTED_VER" ] || s1="FEJL ($INSTALLED != $WANTED_VER)"
if [ "$st_ok" -gt 0 ] && [ "$ST_EXIT" != "139" ]; then s2="OK (exit=$ST_EXIT)"; else s2="FEJL (exit=$ST_EXIT)"; fi
if [ "$SCAN_EXIT" = "0" ] || [ "$SCAN_EXIT" = "1" ]; then s3="OK exit=$SCAN_EXIT linjer=$scan_lines"; else s3="FEJL exit=$SCAN_EXIT"; fi
if [ -n "$scan_service" ] && [ "${scan_service#*INGEN}" = "$scan_service" ]; then s4="OK ${scan_service}"; else s4="INGEN sensor-tjeneste på systembus"; fi
if [ "$scan_iio" -gt 0 ]; then s5="OK $scan_iio iio-device(s) med in_mag_*"; else s5="ingen in_mag_* (sailjail?)"; fi
if [ "$scan_mag_node" -gt 0 ]; then s6="OK sensord-noder med 'magnetometer' fundet"; else s6="ingen magnetometer-node i scan"; fi
if [ -n "$a_kilde" ] && [ "$a_samples" -ge 10 ] && [ "$AUTO_EXIT" != "139" ]; then s7="OK kilde=$a_kilde prøver=$a_samples B=${a_B:-?}"; else s7="FEJL kilde=${a_kilde:-ingen} prøver=$a_samples exit=$AUTO_EXIT"; fi
if [ -n "$s_kilde" ] && [ "$s_samples" -ge 10 ] && [ "$SENSORD_EXIT" != "139" ]; then s8="OK kilde=$s_kilde prøver=$s_samples"; else s8="FEJL/ikke-tilgængelig kilde=${s_kilde:-ingen} prøver=$s_samples exit=$SENSORD_EXIT"; fi
if [ -n "$i_kilde" ] && [ "$i_samples" -ge 10 ] && [ "$IIO_EXIT" != "139" ]; then s9="OK kilde=$i_kilde prøver=$i_samples"; else s9="FEJL/ikke-tilgængelig kilde=${i_kilde:-ingen} prøver=$i_samples exit=$IIO_EXIT"; fi
if [ "$cal_fit" -gt 0 ] && [ "$CAL_EXIT" != "139" ]; then s10="OK center=(${cal_center:-?})"; else s10="FEJL/ikke nok bevægelse (exit=$CAL_EXIT)"; fi

# PASS hvis: install OK + selftest OK + scan kørte + mindst én live-kilde
# leverede ≥10 prøver uden SIGSEGV.
if [ "$INSTALLED" = "$WANTED_VER" ] && [ "$st_ok" -gt 0 ] && [ "$ST_EXIT" != "139" ] \
   && { [ "$SCAN_EXIT" = "0" ] || [ "$SCAN_EXIT" = "1" ]; } \
   && { { [ -n "$a_kilde" ] && [ "$a_samples" -ge 10 ] && [ "$AUTO_EXIT" != "139" ]; } \
        || { [ -n "$s_kilde" ] && [ "$s_samples" -ge 10 ] && [ "$SENSORD_EXIT" != "139" ]; } \
        || { [ -n "$i_kilde" ] && [ "$i_samples" -ge 10 ] && [ "$IIO_EXIT" != "139" ]; }; }; then
    resultat="PASS"
else
    resultat="FAIL"
fi

{
    echo "=============================================================="
    echo " RAPPORT — Nordr kompasdiagnostik på Jolla Phone 2026"
    echo "=============================================================="
    echo "Dato:        $(date '+%Y-%m-%d %H:%M:%S')"
    echo "RPM:         $NAME"
    echo "Installeret: $(rpm -q "$PKG" 2>/dev/null || echo '?')"
    echo
    echo "[1]  Install af RPM ............... $s1"
    echo "[2]  Selftest (syntetisk, qemu-venlig) $s2"
    echo "[3]  Scan kørte ................... $s3"
    echo "[4]  sensord på systembus ......... $s4"
    echo "[5]  IIO in_mag_* ................. $s5"
    echo "[6]  magnetometer-node i sensord .. $s6"
    echo "[7]  Live auto (sensord->iio->evdev) $s7"
    echo "[8]  Live sensord alene ........... $s8"
    echo "[9]  Live iio alene ............... $s9"
    echo "[10] Kalibrering (kugle-fit) ...... $s10"
    echo
    echo "--------------------------------------------------------------"
    echo " SAMLET RESULTAT: $resultat"
    echo "=============================================================="
    echo " (fulde logs på enheden: $ST_LOG $SCAN_LOG $LIVE_AUTO_LOG $LIVE_SENSORD_LOG $LIVE_IIO_LOG $CAL_LOG)"
    echo " Kopier også gerne relevante uddrag af scan-loggen — den viser"
    echo " præcis hvilke sensord-noder/properties kompasset har."
} > "$RAPPORT"

echo
echo "=== KOPIÉR FRA HER (kopiér ind i PR/issue) ==="
cat "$RAPPORT"
echo "=== KOPIÉR TIL HER ==="
echo
echo "Rapport gemt på enheden: $RAPPORT"
[ "$resultat" = "PASS" ]
