#!/bin/sh
# ============================================================================
# Nordr — on-device install/opdatering af kompasdiagnostik på Jolla Phone 2026.
#
# ÉN kommandolinje i telefonens terminal (pipe-formen virker, fordi scriptet
# re-exec'er sig selv med stdin fra /dev/tty, så devel-su stadig kan spørge
# om kodeord):
#   curl -fsSL https://raw.githubusercontent.com/storefyr/Nordr/main/scripts/install.sh | sh
# Alternativt to trin (samme resultat):
#   curl -fsSL https://raw.githubusercontent.com/storefyr/Nordr/main/scripts/install.sh -o /tmp/nordr-install.sh && sh /tmp/nordr-install.sh
#
# Valgfrit argument = ønsket version (f.eks. "0.1.0") eller release-nr (f.eks. "1"):
#   curl -fsSL .../scripts/install.sh | sh -s -- 0.1.0
# Hvis den version ikke er på GitHub endnu, venter scriptet og prøver hver 12. sekund.
# ============================================================================
set -u

REPO="storefyr/Nordr"
BRANCH="${NORDR_BRANCH:-main}"
API="https://api.github.com/repos/${REPO}/releases/latest"
PKG="nordr"
TMP="${TMPDIR:-/tmp}/${PKG}-latest.aarch64.rpm"
SELF_URL="${NORDR_SELF_URL:-https://raw.githubusercontent.com/${REPO}/${BRANCH}/scripts/install.sh}"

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

# Bootstrap til én-linjes-kørsel (curl ... | sh): hvis stdin ikke er en terminal,
# hent scriptet til en fil og kør det igen med stdin fra /dev/tty, så devel-su
# stadig kan spørge om kodeord på terminalen.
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

WANT="${1:-}"
if [ -n "$WANT" ]; then
    WANT=$(printf '%s' "$WANT" | sed -E 's/^v//')
    echo "Ønsker version: ${WANT} (venter indtil den findes; prøver hver 12. sekund)"
fi

echo "[1/3] Henter release-info for ${REPO} ..."
attempt=0
URL=""
while :; do
    attempt=$((attempt + 1))
    URL=""
    if JSON=$(fetch "$API"); then
        if [ -n "$WANT" ]; then
            case "$WANT" in
                *.*) PAT="${PKG}-${WANT}-[0-9]*\\.aarch64\\.rpm$" ;;   # versionsnummer, f.eks. 0.1.0
                *)   PAT="[-]${WANT}\\.aarch64\\.rpm$" ;;               # release-nr, f.eks. 1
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
echo "Installeret nu: $(rpm -q "$PKG" 2>/dev/null || echo 'ikke installeret')"

echo "[2/3] Downloader ${NAME} ..."
if ! fetch "$URL" "$TMP"; then
    echo "Fejl: download fejlede." >&2
    exit 1
fi

echo "[3/3] Installerer/opdaterer ${PKG} ..."
if ! command -v devel-su >/dev/null 2>&1; then
    echo "Fejl: devel-su findes ikke — aktiver Udviklerværktøjer (Indstillinger -> Udviklerværktøjer)." >&2
    echo "Manuel fallback: devel-su rpm -Uvh --replacepkgs $TMP" >&2
    exit 1
fi
# rpm først: pkcon's polkit-auth virker ikke i scripts ("Auth failed:
# Authentication failure"), mens `devel-su rpm -Uvh --replacepkgs` kun skal
# bruge kodeordet én gang (--replacepkgs så samme versionsnummer også
# overskrives). pkcon er kun fallback hvis rpm-binarien mangler.
# (Erfaring fra Kubbi/Straumr/Sko-a.)
install_ok=0
if command -v rpm >/dev/null 2>&1; then
    if devel-su rpm -Uvh --replacepkgs "$TMP"; then
        install_ok=1
    else
        echo "rpm -Uvh fejlede (exit $?) — prøver pkcon som fallback ..." >&2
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
fi
# Streng verifikation: pakken SKAL være installeret i den downloadede
# version — ellers fejler scriptet (så en mislykket auth aldrig rapporteres
# som succes).
WANTED_VER=$(printf '%s' "$NAME" | sed -E "s/^${PKG}-//; s/\.aarch64\.rpm$//")
INSTALLED=$(rpm -q "$PKG" 2>/dev/null | sed -E "s/^${PKG}-//; s/\.aarch64$//" || true)
if [ "$INSTALLED" = "$WANTED_VER" ]; then
    echo "Installeret/opdateret: $(rpm -q "$PKG")"
else
    echo "FEJL: ${PKG} blev ikke installeret (rpm -q: ${INSTALLED:-ikke installeret}; ønsket: $WANTED_VER)." >&2
    echo "Tjek at Udviklerværktøjer er aktiveret og kodeordet er sat." >&2
    echo "Manuel fallback: devel-su rpm -Uvh --replacepkgs $TMP" >&2
    exit 1
fi
# Kør diagnostikken MED DET SAMME — ingen manuel kommandoindtastning nødvendig.
BIN="/usr/bin/nordr-kompas-diag"
echo "Færdig — kører kompasdiagnostik nu (selftest + scan + live 10s) ..."
echo
"$BIN" selftest
"$BIN" scan --log /tmp/nordr-scan.txt
"$BIN" live --source auto --duration 10 --log /tmp/nordr-live.txt
echo
echo "App-ikonet 'Nordr kompasdiagnostik' i app-rækken kører samme diagnostik igen ved klik."
echo "Ved problemer: scripts/on-device-check.sh (kopier-venlig rapport)."
