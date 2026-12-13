#!/bin/zsh
# maxxecu-macos installer: MaxxECU MTune on macOS under Wine, ready to connect.
#
#   curl -fsSL https://raw.githubusercontent.com/andikasulis/maxxecu-macos/main/install.sh | zsh
#   ./install.sh [path/to/MTune-Installer-x.y.z.msi]
#
# You download the MTune installer (.msi) from maxxecu.com yourself; without
# an argument the newest ~/Downloads/MTune-Installer-*.msi is used.
#
# Installs (each step is skipped when already done, so re-running is safe):
#   Wine 11.18 (Gcenx), patched for Rosetta on Apple Silicon. A Wine already
#     installed by link-ecu-macos ("Wine PCLink.app") is reused.
#   a Wine prefix with MTune (it runs on wine-mono, which comes with Wine)
#   ftdi-bridge (USB for the MaxxECU's FT230X) and "MaxxECU MTune.app"
#
# Downloads come from their official sources and are checked against a
# pinned SHA-256 (or git commit) before use.
#
# Environment overrides: MAXXECU_HOME, WINE_APP, WINEPREFIX, LAUNCHER_DIR, CACHE_DIR.
emulate -R zsh
setopt err_exit pipe_fail no_unset

# ---------- pinned sources ----------
REPO_URL=https://github.com/andikasulis/maxxecu-macos.git
REF_URL=https://github.com/hardparking/link-ecu-linux-tuning.git
REF_COMMIT=b0bf6edf21738858b91a7ae48296905517378dc1
WINE_URL=https://github.com/Gcenx/macOS_Wine_builds/releases/download/11.18/wine-devel-11.18-macos-x64.tar.xz
WINE_SHA=aa0ea4c82e636ae7bca2076387cb0a5affa26509ad13f119ecd0d62bd7ba6f82

MIN_FREE_GB=3
TOTAL_STEPS=8
MSI_TIMEOUT=900        # seconds the MTune installer may run
HOMEBREW_GUIDE='https://github.com/andikasulis/link-ecu-macos/blob/main/docs/homebrew.md'
LINK_ECU_WINE="$HOME/Applications/Wine PCLink.app"
LINK_ECU_MARKER=.link-ecu-macos-patched
OUR_MARKER=.maxxecu-macos-patched

# ---------- settings ----------
here=${0:A:h}
if [[ -z ${MAXXECU_HOME:-} && -f $here/bridge/Makefile ]]; then
    MAXXECU_HOME=$here # running from a checkout: use it as is
fi
: ${MAXXECU_HOME:="$HOME/Library/Application Support/maxxecu-macos"}
# link-ecu-macos's Wine is the same build (Gcenx 11.18, Rosetta-patched): reuse it.
link_ecu_wine_ok() {
    [[ -f $LINK_ECU_WINE/Contents/Resources/$LINK_ECU_MARKER ]] ||
        [[ $("$LINK_ECU_WINE/Contents/Resources/wine/bin/wine" --version 2>/dev/null) == wine-11.18 ]]
}
if [[ -z ${WINE_APP:-} ]]; then
    if link_ecu_wine_ok; then
        WINE_APP=$LINK_ECU_WINE
    else
        WINE_APP="$HOME/Applications/Wine MTune.app"
    fi
fi
: ${WINEPREFIX:="$HOME/.wine-mtune"}
: ${LAUNCHER_DIR:="$HOME/Applications"}
: ${CACHE_DIR:="$HOME/Library/Caches/maxxecu-macos"}
export WINEPREFIX WINEDEBUG=-all

WINE_BIN=$WINE_APP/Contents/Resources/wine/bin
WINE=$WINE_BIN/wine
REF_DIR=$MAXXECU_HOME/vendor/link-ecu-linux-tuning
MTUNE_DIR=$WINEPREFIX/drive_c/Program\ Files\ \(x86\)/MaxxECU\ MTune
APP=$LAUNCHER_DIR/MaxxECU\ MTune.app
LOG=$CACHE_DIR/install.log
msi=

# ---------- output ----------
step_no=0
step() { step_no=$((step_no + 1)); print -P "\n%B%F{blue}==> [$step_no/$TOTAL_STEPS] $*%f%b"; }
info() { print "    $*"; }
ok()   { print -P "    %F{green}✓%f $*"; }
warn() { print -P "    %F{yellow}!%f $*"; }
die()  { print -P "\n%F{red}✗ $*%f" >&2; print "  Log: $LOG" >&2; exit 1; }

usage() {
    cat <<'EOF'
Usage: install.sh [path/to/MTune-Installer-x.y.z.msi]
  Without a path, the newest ~/Downloads/MTune-Installer-*.msi is used.
  Download MTune from https://www.maxxecu.com (Downloads) first.
EOF
}

# ---------- helpers ----------
# The hardware, not the current process: under Rosetta `uname -m` says x86_64.
is_apple_silicon() { [[ $(sysctl -n hw.optional.arm64 2>/dev/null) == 1 ]]; }

run_logged() { "$@" >>"$LOG" 2>&1; }

sha_ok() { [[ -f $1 ]] && [[ $(shasum -a 256 "$1" | cut -d' ' -f1) == $2 ]]; }

# fetch URL SHA256 -> prints the cached path; downloads only when missing or bad
fetch() {
    local url=$1 sha=$2 dest=$CACHE_DIR/${1:t}
    if sha_ok "$dest" "$sha"; then print -r -- "$dest"; return 0; fi
    info "downloading ${url:t} ..." >&2
    curl -fL --retry 3 --progress-bar -o "$dest.part" "$url" >&2 || die "download failed: $url"
    sha_ok "$dest.part" "$sha" || die "checksum mismatch for ${url:t}; not using it"
    mv -f "$dest.part" "$dest"
    print -r -- "$dest"
}

find_brew() {
    local b
    for b in ${commands[brew]:-} /opt/homebrew/bin/brew /usr/local/bin/brew; do
        [[ -n $b && -x $b ]] && { eval "$("$b" shellenv)"; return 0; }
    done
    return 1
}

brew_need() {
    local p missing=()
    for p in "$@"; do brew list --versions "$p" >/dev/null 2>&1 || missing+=($p); done
    (( ${#missing} == 0 )) && return 0
    info "brew install ${missing[*]}"
    brew install "${missing[@]}" >>"$LOG" 2>&1 || die "brew install ${missing[*]} failed"
}

# "1.162.1" from MTune-Installer-1.162.1.msi
msi_version() { local v=${${1:t}#MTune-Installer-}; print -r -- ${v%.msi}; }

msi_sha() { shasum -a 256 "$1" | cut -d' ' -f1; }

# ---------- steps ----------
preflight() {
    step "Checking this Mac"
    [[ $(uname -s) == Darwin ]] || die "This installer is for macOS."
    if is_apple_silicon; then
        /usr/bin/arch -x86_64 /usr/bin/true 2>/dev/null ||
            die "Rosetta 2 is required. Install it with:\n    softwareupdate --install-rosetta --agree-to-license\n  then run this installer again."
        ok "Apple Silicon, Rosetta 2 present"
    else
        local os=$(sw_vers -productVersion)
        (( ${os%%.*} >= 11 )) || die "Homebrew needs macOS 11 (Big Sur) or newer on an Intel Mac; this Mac has $os."
        ok "Intel Mac, macOS $os (no Rosetta needed)"
    fi
    xcode-select -p >/dev/null 2>&1 ||
        die "Xcode Command Line Tools are required. Install them with:\n    xcode-select --install\n  then run this installer again."
    ok "Command Line Tools"
    find_brew || die "Homebrew is required. Install it (steps for Apple Silicon and Intel):\n    $HOMEBREW_GUIDE\n  then run this installer again."
    ok "Homebrew ($(brew --prefix))"
    local free_gb=$(( $(df -k "$HOME" | awk 'NR==2 {print $4}') / 1024 / 1024 ))
    (( free_gb >= MIN_FREE_GB )) || die "Need at least ${MIN_FREE_GB} GB free in your home folder (have ${free_gb} GB)."
    ok "${free_gb} GB free"
}

find_msi() {
    step "Finding the MTune installer"
    if [[ -z $msi ]]; then
        local found=( $HOME/Downloads/MTune-Installer-*.msi(N.om) )
        (( ${#found} )) || die "No MTune installer found in ~/Downloads.\n  Download it from https://www.maxxecu.com (Downloads), then run this again,\n  or pass its path: install.sh /path/to/MTune-Installer-x.y.z.msi"
        msi=${found[1]}
    fi
    [[ -f $msi ]] || die "$msi not found"
    [[ $(head -c 8 "$msi" | xxd -p) == d0cf11e0a1b11ae1 ]] || die "${msi:t} is not a Windows Installer (.msi) file"
    ok "${msi:t} ($(( $(stat -f %z "$msi") / 1024 / 1024 )) MB)"
    print "MTune installer: $msi sha256 $(shasum -a 256 "$msi" | cut -d' ' -f1)" >>"$LOG"
}

get_sources() {
    step "Getting the bridge and the Wine patch"
    if [[ ! -f $MAXXECU_HOME/bridge/Makefile ]]; then
        mkdir -p "${MAXXECU_HOME:h}"
        run_logged git clone --depth 1 "$REPO_URL" "$MAXXECU_HOME" || die "git clone $REPO_URL failed"
    elif [[ -d $MAXXECU_HOME/.git && $MAXXECU_HOME != "$here" ]]; then
        run_logged git -C "$MAXXECU_HOME" pull --ff-only || warn "could not update $MAXXECU_HOME; using it as is"
    fi
    ok "maxxecu-macos in ${MAXXECU_HOME/#$HOME/~}"
    if ! is_apple_silicon || [[ $WINE_APP == $LINK_ECU_WINE ]]; then
        ok "Wine patch not needed"
        return 0
    fi
    if [[ ! -d $REF_DIR/.git ]]; then
        run_logged git clone "$REF_URL" "$REF_DIR" || die "git clone $REF_URL failed"
    fi
    run_logged git -C "$REF_DIR" fetch --quiet origin || true
    run_logged git -C "$REF_DIR" -c advice.detachedHead=false checkout --quiet "$REF_COMMIT" ||
        die "reference repo commit $REF_COMMIT not found"
    [[ $(git -C "$REF_DIR" rev-parse HEAD) == $REF_COMMIT ]] || die "reference repo is not at the pinned commit"
    ok "link-ecu-linux-tuning at ${REF_COMMIT[1,7]} (Rosetta patch for Wine)"
}

install_wine() {
    step "Wine 11.18"
    if [[ -f $WINE_APP/Contents/Resources/$OUR_MARKER ]] || { [[ $WINE_APP == $LINK_ECU_WINE ]] && link_ecu_wine_ok; }; then
        ok "using ${WINE_APP/#$HOME/~}"
        return 0
    fi
    [[ -e $WINE_APP ]] && die "$WINE_APP exists but wasn't set up by this installer.\n  Move it away (or set WINE_APP to another path) and run again."
    local tarball tmp
    tarball=$(fetch "$WINE_URL" "$WINE_SHA") || exit 1
    tmp=$(mktemp -d "$CACHE_DIR/wine.XXXXXX")
    tar -xf "$tarball" -C "$tmp" || die "could not unpack Wine"
    mkdir -p "${WINE_APP:h}"
    mv "$tmp/Wine Devel.app" "$WINE_APP"
    rmdir "$tmp"
    xattr -dr com.apple.quarantine "$WINE_APP" 2>/dev/null || true
    if is_apple_silicon; then
        python3 -I "$REF_DIR/macos/wine-patch/patch_wow64cpu.py" \
            "$WINE_APP/Contents/Resources/wine/lib/wine/x86_64-windows/wow64cpu.dll" >>"$LOG" 2>&1 ||
            die "patching wow64cpu.dll failed"
        ok "patched wow64cpu.dll for Rosetta"
    fi
    touch "$WINE_APP/Contents/Resources/$OUR_MARKER"
    ok "installed as ${WINE_APP/#$HOME/~}"
}

setup_prefix() {
    step "Preparing the Wine prefix ${WINEPREFIX/#$HOME/~}"
    if [[ ! -f $WINEPREFIX/system.reg ]]; then
        info "first start of Wine, this takes a minute ..."
        run_logged "$WINE_BIN/wineboot" -i || die "wineboot failed"
    fi
    # Wine links the Windows Desktop to the Mac's; MTune's setup would drop
    # a useless .lnk there. Give the prefix its own Desktop folder.
    local desktop=$WINEPREFIX/drive_c/users/$USER/Desktop
    if [[ -L $desktop ]]; then rm "$desktop" && mkdir "$desktop"; fi
    ok "prefix ready (.NET by wine-mono)"
}

install_mtune() {
    step "Installing MTune $(msi_version "$msi")"
    local marker=$MTUNE_DIR/.maxxecu-macos-msi sha=$(msi_sha "$msi")
    if [[ -f $MTUNE_DIR/MaxxECU.exe && -f $marker && $(<$marker) == $sha ]]; then
        ok "already installed from ${msi:t}"
        return 0
    fi
    info "running the MTune installer (silent, a minute or two) ..."
    local win_msi pid t=0
    win_msi=$("$WINE" winepath -w "$msi" 2>>"$LOG") || die "winepath failed"
    "$WINE" msiexec /i "$win_msi" /qn >>"$LOG" 2>&1 &
    pid=$!
    while kill -0 $pid 2>/dev/null; do
        sleep 5; t=$((t + 5))
        (( t < MSI_TIMEOUT )) && continue
        "$WINE_BIN/wineserver" -k >>"$LOG" 2>&1 || true
        die "the MTune installer didn't finish within ${MSI_TIMEOUT}s"
    done
    wait $pid || die "the MTune installer failed"
    [[ -f $MTUNE_DIR/MaxxECU.exe ]] || die "MTune did not install (see log)"
    print -r -- "$sha" >"$marker"
    ok "MTune installed"
}

build_bridge() {
    step "Building the USB bridge"
    brew_need libftdi libusb pkg-config
    run_logged make -C "$MAXXECU_HOME/bridge" ftdi-bridge || die "building ftdi-bridge failed"
    [[ -f $MAXXECU_HOME/bridge/ftd2xx64.dll ]] || die "bridge/ftd2xx64.dll is missing from $MAXXECU_HOME"
    [[ -f $MTUNE_DIR/ftd2xx64.dll.orig ]] || cp "$MTUNE_DIR/ftd2xx64.dll" "$MTUNE_DIR/ftd2xx64.dll.orig"
    cp "$MAXXECU_HOME/bridge/ftd2xx64.dll" "$MTUNE_DIR/ftd2xx64.dll"
    ok "ftdi-bridge built; MTune's ftd2xx64.dll replaced (FTDI's kept as ftd2xx64.dll.orig)"
}

make_launcher() {
    step "Creating ${APP/#$HOME/~}"
    source "$MAXXECU_HOME/scripts/make-app.zsh"
    local icns=$CACHE_DIR/mtune.icns ico=$CACHE_DIR/mtune.ico png=$CACHE_DIR/mtune.png
    if python3 -I "$MAXXECU_HOME/scripts/exe-icon.py" "$MTUNE_DIR/MaxxECU.exe" "$ico" >>"$LOG" 2>&1 &&
       sips -s format png "$ico" --out "$png" >>"$LOG" 2>&1 &&
       sips -z 256 256 "$png" >>"$LOG" 2>&1 &&
       sips -s format icns "$png" --out "$icns" >>"$LOG" 2>&1; then
        :
    else
        icns=$WINE_APP/Contents/Resources/winehq.icns
    fi
    local body
    body="export WINE=${(q)WINE} WINEPREFIX=${(q)WINEPREFIX}
nohup ${(q)MAXXECU_HOME}/scripts/mtune >/dev/null 2>&1 &"
    mkdir -p "$LAUNCHER_DIR"
    make_app "$APP" io.github.andikasulis.maxxecu-macos.mtune "$icns" "$body"
    ok "open it with Spotlight (⌘ Space, type MTune) or Launchpad"
}

summary() {
    "$WINE_BIN/wineserver" -k >/dev/null 2>&1 || true
    print -P "\n%B%F{green}Done.%f%b"
    cat <<EOF

  Open MTune:   Spotlight (⌘ Space) → "MaxxECU MTune", or Launchpad
                (${APP/#$HOME/~})
  Connect:      power the ECU, plug in its USB cable, then open MTune;
                it finds the ECU by itself (no COM port to choose).
  Log:          $LOG
EOF
}

main() {
    local a
    for a in "$@"; do
        case $a in
            -h|--help) usage; exit 0 ;;
            -*) usage >&2; exit 2 ;;
            *) msi=${a:A} ;;
        esac
    done
    mkdir -p "$CACHE_DIR"
    print "== install.sh $(date) on $(sw_vers -productVersion) $(uname -m)" >>"$LOG"
    preflight
    find_msi
    get_sources
    install_wine
    setup_prefix
    install_mtune
    build_bridge
    make_launcher
    summary
}

main "$@"
