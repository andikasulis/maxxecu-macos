#!/bin/zsh
# maxxecu-macos installer: MaxxECU MTune on macOS under Wine, ready to connect.
#
#   curl -fsSL https://raw.githubusercontent.com/andikasulis/maxxecu-macos/main/install.sh | zsh
#   ./install.sh [path/to/MTune-Installer-x.y.z.msi]
#   ./install.sh --uninstall [--yes]
#
# Needs nothing but macOS 11 or newer (and Rosetta 2 on Apple Silicon, which
# it offers to install): no Homebrew, no Xcode tools. It uses the newest
# ~/Downloads/MTune-Installer-*.msi, or downloads the current one from
# maxxecu.com.
#
# Installs (each step is skipped when already done, so re-running is safe,
# and re-running also updates):
#   Wine 11.18 (Gcenx), patched for Rosetta on Apple Silicon. A Wine already
#     installed by link-ecu-macos ("Wine PCLink.app") is reused.
#   a Wine prefix with MTune (it runs on wine-mono, which comes with Wine)
#   the USB bridge for the MaxxECU's FT230X and "MaxxECU MTune.app"
#
# Wine and the Wine patch are checked against pinned SHA-256s; MTune comes
# over HTTPS from maxxecu.com's own download server.
#
# Environment overrides: MAXXECU_HOME, WINE_APP, WINEPREFIX, LAUNCHER_DIR, CACHE_DIR.
emulate -R zsh
setopt err_exit pipe_fail no_unset

# ---------- pinned sources ----------
REPO_TARBALL=https://codeload.github.com/andikasulis/maxxecu-macos/tar.gz/refs/heads/main
WINE_URL=https://github.com/Gcenx/macOS_Wine_builds/releases/download/11.18/wine-devel-11.18-macos-x64.tar.xz
WINE_SHA=aa0ea4c82e636ae7bca2076387cb0a5affa26509ad13f119ecd0d62bd7ba6f82
WOW64CPU_SHA=1479d4dc375016cdc0f9417663169da08a9a761714c72f4a8fe346c6540922af          # as shipped
WOW64CPU_PATCHED_SHA=fa7ac04e2b3aa68386a774140653f681e16c47925c266a53018d8979695c9a0f  # wine/wow64cpu-rosetta.dll
MTUNE_PAGE=https://www.maxxecu.com/downloads
MTUNE_CDN=https://cdn.maxxecu.com/MTune/

MIN_MACOS=11
MIN_FREE_GB=4
TOTAL_STEPS=7
MSI_TIMEOUT=900        # seconds the MTune installer may run
MSI_TRIES=3
MSI_SKIP_DRIVER=(RADIOBUTTONGROUP_1_PROP=Old DriverInstalled=1)
LINK_ECU_WINE="$HOME/Applications/Wine PCLink.app"
LINK_ECU_MARKER=.link-ecu-macos-patched
OUR_MARKER=.maxxecu-macos-patched

# ---------- settings ----------
here=${0:A:h}
from_checkout=0
if [[ -z ${MAXXECU_HOME:-} && -f $here/bridge/Makefile ]]; then
    MAXXECU_HOME=$here # running from a checkout: use it as is
    from_checkout=1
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
WOW64CPU_PATH=Contents/Resources/wine/lib/wine/x86_64-windows/wow64cpu.dll
MTUNE_DIR=$WINEPREFIX/drive_c/Program\ Files\ \(x86\)/MaxxECU\ MTune
APP=$LAUNCHER_DIR/MaxxECU\ MTune.app
: ${LOGS_DIR:="$HOME/Library/Logs/maxxecu-macos"}
LOG=$CACHE_DIR/install.log
msi=
msi_downloaded=0
assume_yes=0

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
       install.sh --uninstall [--yes]
  --yes answers yes to every question (Rosetta 2, uninstall).
  Without a path, the newest ~/Downloads/MTune-Installer-*.msi is used,
  or the current MTune is downloaded from maxxecu.com.
EOF
}

# ---------- helpers ----------
# The hardware, not the current process: under Rosetta `uname -m` says x86_64.
is_apple_silicon() { [[ $(sysctl -n hw.optional.arm64 2>/dev/null) == 1 ]]; }

has_rosetta() { /usr/bin/arch -x86_64 /usr/bin/true 2>/dev/null; }

run_logged() { "$@" >>"$LOG" 2>&1; }

sha256() {
    if (( $+commands[shasum] )); then shasum -a 256 "$1" | cut -d' ' -f1
    else openssl dgst -sha256 -r "$1" | cut -d' ' -f1; fi
}

sha_ok() { [[ -f $1 ]] && [[ $(sha256 "$1") == $2 ]]; }

# Yes/no from the keyboard, also when this script arrives through a pipe.
ask_yes() {
    local answer
    (( assume_yes )) && return 0
    { print -n "    $1 [Y/n] " >/dev/tty && read -r answer </dev/tty; } 2>/dev/null || return 1
    [[ -z $answer || $answer == [Yy]* ]]
}

download() {   # URL DEST
    curl -fL --retry 3 --progress-bar -o "$2.part" "$1" || { rm -f "$2.part"; return 1; }
    mv -f "$2.part" "$2"
}

# fetch URL SHA256 -> prints the cached path; downloads only when missing or bad
fetch() {
    local url=$1 sha=$2 dest=$CACHE_DIR/${1:t}
    if sha_ok "$dest" "$sha"; then print -r -- "$dest"; return 0; fi
    info "downloading ${url:t} ..." >&2
    download "$url" "$dest" >&2 || die "download failed: $url"
    sha_ok "$dest" "$sha" || { rm -f "$dest"; die "checksum mismatch for ${url:t}; not using it"; }
    print -r -- "$dest"
}

is_msi() { [[ -f $1 && $(head -c 8 "$1" | xxd -p) == d0cf11e0a1b11ae1 ]]; }

# "1.162.1" from MTune-Installer-1.162.1.msi
msi_version() { local v=${${1:t}#MTune-Installer-}; print -r -- ${v%.msi}; }

# ---------- steps ----------
need_rosetta() {
    has_rosetta && return 0
    warn "Rosetta 2 (Apple's translator for Intel apps) is needed and not installed."
    ask_yes "Install Rosetta 2 now? This accepts Apple's Rosetta license." ||
        die "Rosetta 2 is required. Install it with:\n    softwareupdate --install-rosetta --agree-to-license\n  then run this installer again."
    info "installing Rosetta 2 ..."
    /usr/sbin/softwareupdate --install-rosetta --agree-to-license >>"$LOG" 2>&1 || true
    has_rosetta ||
        die "Installing Rosetta 2 failed. Try in Terminal:\n    sudo softwareupdate --install-rosetta --agree-to-license\n  then run this installer again."
}

preflight() {
    step "Checking this Mac"
    [[ $(uname -s) == Darwin ]] || die "This installer is for macOS."
    local os=$(sw_vers -productVersion)
    (( ${os%%.*} >= MIN_MACOS )) || die "MTune on Mac needs macOS $MIN_MACOS (Big Sur) or newer; this Mac has $os."
    if is_apple_silicon; then
        need_rosetta
        ok "Apple Silicon, macOS $os, Rosetta 2 present"
    else
        ok "Intel Mac, macOS $os"
    fi
    local free_gb=$(( $(df -k "$HOME" | awk 'NR==2 {print $4}') / 1024 / 1024 ))
    (( free_gb >= MIN_FREE_GB )) || die "Need at least ${MIN_FREE_GB} GB free on this Mac (have ${free_gb} GB)."
    ok "${free_gb} GB free"
}

get_sources() {
    step "Getting maxxecu-macos"
    if (( from_checkout )); then
        ok "using this checkout, ${MAXXECU_HOME/#$HOME/~}"
        return 0
    fi
    local tmp=$CACHE_DIR/src.tar.gz dir
    if ! download "$REPO_TARBALL" "$tmp" 2>>"$LOG"; then
        [[ -x $MAXXECU_HOME/bin/ftdi-bridge ]] || die "could not download maxxecu-macos from GitHub"
        warn "could not download an update; using the copy in ${MAXXECU_HOME/#$HOME/~}"
        return 0
    fi
    dir=$(mktemp -d "$CACHE_DIR/src.XXXXXX")
    tar -xzf "$tmp" -C "$dir" --strip-components 1 || die "could not unpack maxxecu-macos"
    rm -f "$tmp"
    [[ -x $dir/bin/ftdi-bridge && -f $dir/bridge/ftd2xx64.dll ]] || die "the download of maxxecu-macos is incomplete"
    mkdir -p "${MAXXECU_HOME:h}"
    rm -rf "$MAXXECU_HOME"
    mv "$dir" "$MAXXECU_HOME"
    ok "maxxecu-macos in ${MAXXECU_HOME/#$HOME/~}"
}

# The download link on maxxecu.com/downloads, e.g. .../MTune-Installer-1.162.1.msi
latest_msi_url() {
    curl -fsSL --retry 3 "$MTUNE_PAGE" 2>>"$LOG" |
        grep -oE "${MTUNE_CDN//./\\.}MTune-Installer-[0-9.]+\\.msi" | head -n 1
}

download_msi() {
    local url
    url=$(latest_msi_url) || true
    [[ -n $url ]] || die "Could not find the MTune download on $MTUNE_PAGE.\n  Download MTune there yourself, leave it in Downloads, and run this again."
    msi=$CACHE_DIR/${url:t}
    msi_downloaded=1
    is_msi "$msi" && return 0
    info "downloading ${url:t} from maxxecu.com (about 300 MB) ..."
    download "$url" "$msi" || die "download failed: $url"
}

find_msi() {
    step "Getting the MTune installer"
    if [[ -z $msi ]]; then
        local found=( $HOME/Downloads/MTune-Installer-*.msi(N.om) )
        if (( ${#found} )); then msi=${found[1]}; else download_msi; fi
    fi
    [[ -f $msi ]] || die "$msi not found"
    is_msi "$msi" || die "${msi:t} is not a Windows Installer (.msi) file"
    ok "${msi:t} ($(( $(stat -f %z "$msi") / 1024 / 1024 )) MB)"
    print "MTune installer: $msi sha256 $(sha256 "$msi")" >>"$LOG"
}

# Rosetta can leave a thread in 32-bit mode in Wine's wow64 switch; the
# patched DLL (see wine/README.md) re-issues the switch.
patch_wine_for_rosetta() {   # WINE.app
    local dll=$1/$WOW64CPU_PATH patched=$MAXXECU_HOME/wine/wow64cpu-rosetta.dll
    sha_ok "$dll" "$WOW64CPU_PATCHED_SHA" && return 0
    sha_ok "$dll" "$WOW64CPU_SHA" || die "unexpected wow64cpu.dll in Wine; not patching it"
    sha_ok "$patched" "$WOW64CPU_PATCHED_SHA" || die "wine/wow64cpu-rosetta.dll is missing or damaged"
    cp "$patched" "$dll"
    ok "patched Wine for Rosetta"
}

install_wine() {
    step "Wine 11.18"
    if [[ -f $WINE_APP/Contents/Resources/$OUR_MARKER ]] || { [[ $WINE_APP == $LINK_ECU_WINE ]] && link_ecu_wine_ok; }; then
        ok "using ${WINE_APP/#$HOME/~}"
        return 0
    fi
    [[ -e $WINE_APP ]] && die "$WINE_APP exists but wasn't set up by this installer.\n  Move it away (or set WINE_APP to another path) and run again."
    local tarball tmp new
    tarball=$(fetch "$WINE_URL" "$WINE_SHA") || exit 1
    tmp=$(mktemp -d "$CACHE_DIR/wine.XXXXXX")
    new=$tmp/Wine\ Devel.app
    tar -xf "$tarball" -C "$tmp" || die "could not unpack Wine"
    if is_apple_silicon; then patch_wine_for_rosetta "$new"; fi
    touch "$new/Contents/Resources/$OUR_MARKER"
    mkdir -p "${WINE_APP:h}"
    mv "$new" "$WINE_APP"
    rmdir "$tmp"
    rm -f "$tarball"   # 190 MB; the installed app is all that's needed
    xattr -dr com.apple.quarantine "$WINE_APP" 2>/dev/null || true
    ok "installed as ${WINE_APP/#$HOME/~}"
}

setup_prefix() {
    step "Preparing Windows (Wine prefix ${WINEPREFIX/#$HOME/~})"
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

run_msi() {
    local win_msi win_log pid t=0
    win_msi=$("$WINE" winepath -w "$msi" 2>>"$LOG") || die "winepath failed"
    win_log=$("$WINE" winepath -w "$CACHE_DIR/msiexec.log" 2>>"$LOG") || die "winepath failed"
    # The MSI's own FTDI driver setup (DPInst) can't work under Wine and
    # stops at an error box; these properties make the MSI skip it. MTune
    # reaches USB through the bridge instead.
    "$WINE" msiexec /i "$win_msi" /qn $MSI_SKIP_DRIVER '/l*v' "$win_log" >>"$LOG" 2>&1 &
    pid=$!
    while kill -0 $pid 2>/dev/null; do
        sleep 5; t=$((t + 5))
        (( t < MSI_TIMEOUT )) && continue
        "$WINE_BIN/wineserver" -k >>"$LOG" 2>&1 || true
        die "the MTune installer didn't finish within ${MSI_TIMEOUT}s"
    done
    local rc=0
    wait $pid || rc=$?
    print "msiexec exit $rc" >>"$LOG"
    return $rc
}

install_mtune() {
    step "Installing MTune $(msi_version "$msi") and the USB bridge"
    local marker=$MTUNE_DIR/.maxxecu-macos-msi sha=$(sha256 "$msi")
    if [[ -f $MTUNE_DIR/MaxxECU.exe && -f $marker && $(<$marker) == $sha ]]; then
        ok "MTune already installed from ${msi:t}"
    else
        info "running the MTune installer (silent, a minute or two) ..."
        # On a fresh prefix the installer's 32-bit helper sometimes dies
        # partway (exit 91 under Rosetta); the MSI rolls back, and running it
        # again completes it.
        local try
        for try in {1..$MSI_TRIES}; do
            run_msi && break
            "$WINE_BIN/wineserver" -k >>"$LOG" 2>&1 || true
            (( try < MSI_TRIES )) || die "the MTune installer failed (its log: $CACHE_DIR/msiexec.log)"
            info "the MTune installer stopped early; trying again ($((try + 1))/$MSI_TRIES) ..."
        done
        [[ -f $MTUNE_DIR/MaxxECU.exe ]] || die "MTune did not install (see log)"
        print -r -- "$sha" >"$marker"
        ok "MTune installed"
    fi
    if (( msi_downloaded )); then rm -f "$msi"; fi   # 300 MB; fetched again if ever needed
    [[ -x $MAXXECU_HOME/bin/ftdi-bridge && -f $MAXXECU_HOME/bridge/ftd2xx64.dll ]] ||
        die "the USB bridge is missing from ${MAXXECU_HOME/#$HOME/~}"
    [[ -f $MTUNE_DIR/ftd2xx64.dll.orig ]] || cp "$MTUNE_DIR/ftd2xx64.dll" "$MTUNE_DIR/ftd2xx64.dll.orig"
    cp "$MAXXECU_HOME/bridge/ftd2xx64.dll" "$MTUNE_DIR/ftd2xx64.dll"
    ok "USB bridge in place (FTDI's ftd2xx64.dll kept as ftd2xx64.dll.orig)"
}

make_icon() {   # -> prints an .icns path
    local icns=$CACHE_DIR/mtune.icns ico=$CACHE_DIR/mtune.ico png=$CACHE_DIR/mtune.png
    if "$MAXXECU_HOME/bin/exe-icon" "$MTUNE_DIR/MaxxECU.exe" "$ico" >>"$LOG" 2>&1 &&
       sips -s format png "$ico" --out "$png" >>"$LOG" 2>&1 &&
       sips -z 256 256 "$png" >>"$LOG" 2>&1 &&
       sips -s format icns "$png" --out "$icns" >>"$LOG" 2>&1; then
        print -r -- "$icns"
    else
        print -r -- "$WINE_APP/Contents/Resources/winehq.icns"
    fi
    rm -f "$ico" "$png"
}

make_launcher() {
    step "Creating ${APP/#$HOME/~}"
    source "$MAXXECU_HOME/scripts/make-app.zsh"
    local body
    body="export WINE=${(q)WINE} WINEPREFIX=${(q)WINEPREFIX}
nohup ${(q)MAXXECU_HOME}/scripts/mtune >/dev/null 2>&1 &"
    mkdir -p "$LAUNCHER_DIR"
    make_app "$APP" io.github.andikasulis.maxxecu-macos.mtune "$(make_icon)" "$body"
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
  First start:  about a minute on the splash screen; later starts are quicker.
  Log:          $LOG
EOF
}

uninstall() {
    local wine_ours=0 targets
    [[ -f $WINE_APP/Contents/Resources/$OUR_MARKER ]] && wine_ours=1
    targets=("$WINEPREFIX" "$APP" "$CACHE_DIR" "$LOGS_DIR")
    (( from_checkout )) || targets+=("$MAXXECU_HOME")
    (( wine_ours )) && targets+=("$WINE_APP")
    print "This removes MTune and everything this installer set up:"
    print -l -- "    "${^targets/#$HOME/~}
    if (( ! wine_ours )) && [[ -e $WINE_APP ]]; then
        print "  ${WINE_APP/#$HOME/~} stays (link-ecu-macos uses it)."
    fi
    print "  Files you saved in your Mac's own folders (Documents, Desktop, ...) stay."
    local t
    for t in "${targets[@]}"; do
        [[ -n $t && ${t:A} != / && ${t:A} != ${HOME:A} ]] || die "refusing to remove $t"
    done
    ask_yes "Remove them?" || { print "Nothing removed."; return 0; }
    if [[ -x $WINE_BIN/wineserver ]]; then "$WINE_BIN/wineserver" -k >/dev/null 2>&1 || true; fi
    rm -rf -- "${targets[@]}"
    print -P "%F{green}✓%f MTune removed."
}

main() {
    local a do_uninstall=0
    for a in "$@"; do
        case $a in
            -h|--help) usage; exit 0 ;;
            --uninstall) do_uninstall=1 ;;
            -y|--yes) assume_yes=1 ;;
            -*) usage >&2; exit 2 ;;
            *) msi=${a:A} ;;
        esac
    done
    if (( do_uninstall )); then uninstall; exit 0; fi
    mkdir -p "$CACHE_DIR"
    print "== install.sh $(date) on $(sw_vers -productVersion) $(uname -m)" >>"$LOG"
    preflight
    get_sources
    find_msi
    install_wine
    setup_prefix
    install_mtune
    make_launcher
    summary
}

main "$@"
