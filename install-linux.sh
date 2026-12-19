#!/bin/sh
# Install Reflecticon on Linux in one go: download a release's Linux archive, check it against its
# published .sha256, and copy the VST3 plugins and the apps where hosts and the shell look for them.
#
#   curl -fsSL https://raw.githubusercontent.com/joelanders/reflecticon/main/install-linux.sh | sh
#   wget -qO- https://raw.githubusercontent.com/joelanders/reflecticon/main/install-linux.sh | sh
#
# installs every machine from the newest release. Options go after `sh -s --` (run with --help to see
# them): machine names to install only those, --version for another release, --list for the machines.
# This is only another way in: the archives and the steps by hand are unchanged.
#
# A plugin or app of the same name already installed is replaced; nothing else is touched, and nothing
# needs sudo. Downloads use curl, or wget where there is no curl. REFLECTICON_DOWNLOAD_BASE (default:
# the repository's release downloads) is for testing against archives kept elsewhere; with it, give
# --version and the machine names as the archives spell them.

set -eu

REPO="joelanders/reflecticon"

usage() {
    cat <<'EOF'
Install Reflecticon's Linux plugins (VST3) and apps from a GitHub release.

  curl -fsSL https://raw.githubusercontent.com/joelanders/reflecticon/main/install-linux.sh | sh -s -- [options] [machines]

  (no machines)          every machine (the release's Reflecticon-All archive)
  DP2 DPPro ...          only these, as the archives name them, with or without "Reflecticon"
  --version TAG          that release (e.g. v0.6.0-alpha.1) instead of the newest
  --list                 list the release's machines and install nothing

Where things go (set the variable to change it):
  VST3      ~/.vst3          REFLECTICON_VST3_DIR
  apps      ~/.local/bin     REFLECTICON_APP_DIR
EOF
}

# Everything runs from main(), called on the last line: a download of this script cut short runs nothing.
main() {
    vst3_dir=${REFLECTICON_VST3_DIR:-$HOME/.vst3}
    app_dir=${REFLECTICON_APP_DIR:-$HOME/.local/bin}
    base=${REFLECTICON_DOWNLOAD_BASE:-}

    version="" list=0 wanted=""
    while [ $# -gt 0 ]; do
        case $1 in
            --version) [ $# -ge 2 ] || fail "--version needs a release tag, e.g. v0.6.0-alpha.1"; version=$2; shift 2 ;;
            --version=*) version=${1#--version=}; shift ;;
            --list) list=1; shift ;;
            -h|--help) usage; exit 0 ;;
            -*) fail "unknown option $1 (--help lists them)" ;;
            *) wanted="$wanted $1"; shift ;;
        esac
    done

    [ "$(uname -s)" = Linux ] || fail "this installer is for Linux; the release page has the macOS and Windows steps"
    [ "$(uname -m)" = x86_64 ] || fail "the Linux builds are x86_64 only; this machine is $(uname -m)"
    if command -v curl >/dev/null 2>&1; then
        get=curl
    elif command -v wget >/dev/null 2>&1; then
        get=wget
    else
        fail "needs curl or wget to download (install either, e.g. sudo apt install curl)"
    fi
    glibc_check

    if [ -z "$version" ]; then
        [ -z "$base" ] || fail "with REFLECTICON_DOWNLOAD_BASE, give --version"
        say "Finding the newest release of $REPO..."
        version=$(fetch_text "https://api.github.com/repos/$REPO/releases?per_page=1" |
                  sed -n 's/^ *"tag_name": *"\([^"]*\)".*/\1/p' | head -n 1)
        [ -n "$version" ] || fail "could not get the newest release from GitHub (try again, or give --version)"
    fi
    say "Release $version"

    # the release's Linux archives by product (Reflecticon224, ReflecticonDP2, ..., Reflecticon-All)
    products=""
    if [ -z "$base" ]; then
        products=$(fetch_text "https://api.github.com/repos/$REPO/releases/tags/$version" |
                   grep -o "\"name\": *\"Reflecticon[^\"]*-$version-Linux-x86_64\\.tar\\.gz\"" |
                   sed "s/.*\"\\(Reflecticon[^\"]*\\)-$version-Linux-x86_64\\.tar\\.gz\"/\\1/") || true
        [ -n "$products" ] || fail "found no Linux archives in release $version"
        base="https://github.com/$REPO/releases/download"
    fi

    if [ $list -eq 1 ]; then
        say "Machines in $version (give any of these names to install only those):"
        for p in $products; do [ "$p" = Reflecticon-All ] || say "  ${p#Reflecticon}"; done
        exit 0
    fi

    tmp=$(mktemp -d "${TMPDIR:-/tmp}/reflecticon-install.XXXXXX")
    trap 'rm -rf "$tmp"' EXIT
    trap 'exit 130' INT TERM

    if [ -z "$wanted" ]; then
        fetch "Reflecticon-All"
    else
        names=""
        for m in $wanted; do
            p=$(product "$m") || exit 1   # every name checked before any download
            names="$names $p"
        done
        for p in $names; do fetch "$p"; done
    fi

    mkdir -p "$vst3_dir" "$app_dir"
    # every archive unpacked: a folder per machine (Name.vst3 and the app, Name), or the all-in-one's
    # VST3/ and Standalone/ folders; the licences/ folders hold no Reflecticon* files
    {
        find "$tmp/unpacked" -maxdepth 3 -type d -name 'Reflecticon*.vst3' -prune -print
        find "$tmp/unpacked" -maxdepth 3 -type f -name 'Reflecticon*' ! -name '*.*' ! -path '*.vst3/*'
    } | sort > "$tmp/installs"
    n=0
    while IFS= read -r b; do
        name=$(basename "$b")
        case $name in
            *.vst3)
                rm -rf "${vst3_dir:?}/$name"
                cp -R "$b" "$vst3_dir/$name"
                say "  installed $vst3_dir/$name" ;;
            *)
                rm -f "${app_dir:?}/$name"
                cp "$b" "$app_dir/$name"
                chmod 755 "$app_dir/$name"
                say "  installed $app_dir/$name" ;;
        esac
        n=$((n + 1))
    done < "$tmp/installs"
    [ $n -gt 0 ] || fail "the archive held no plugins"

    if [ -e "$vst3_dir/Reflexion224.vst3" ]; then
        say "Note: $vst3_dir/Reflexion224.vst3 is the 224 under its old name. Remove it: hosts get confused by two copies of one plugin."
    fi
    case ":$PATH:" in
        *":$app_dir:"*) ;;
        *) say "Note: $app_dir is not on your PATH: start the apps by their full path, or add the folder to PATH." ;;
    esac

    say ""
    say "Done: $n plugin(s) and app(s) from $version. Restart your host, or rescan its plug-ins."
    say "Each plugin asks for your ROM files the first time it opens (the H910 needs none)."
}

# The builds need glibc 2.39 or later (Ubuntu 24.04): an older one gets a warning, not a refusal.
glibc_check() {
    v=$(getconf GNU_LIBC_VERSION 2>/dev/null | awk '{ print $2 }') || true
    [ -n "$v" ] || return 0   # not glibc, or not known: say nothing
    if [ "$v" != 2.39 ] && printf '%s\n2.39\n' "$v" | sort -t. -k1,1n -k2,2n -c 2>/dev/null; then   # sorted: older
        say "Note: this system has glibc $v; the builds need 2.39 or later (Ubuntu 24.04), so they may not load here."
    fi
}

# a machine's archive name from what was typed ("dp2", "DP2", "ReflecticonDP2"), matched against the
# release's archives without regard to case; as typed when they are unknown (REFLECTICON_DOWNLOAD_BASE)
product() {
    typed=$(printf '%s' "$1" | sed 's/^[Rr][Ee][Ff][Ll][Ee][Cc][Tt][Ii][Cc][Oo][Nn]//')
    [ -n "$products" ] || { printf 'Reflecticon%s\n' "$typed"; return; }
    want=$(printf '%s' "$typed" | tr '[:upper:]' '[:lower:]')
    for p in $products; do
        if [ "$p" != Reflecticon-All ] && [ "$(printf '%s' "${p#Reflecticon}" | tr '[:upper:]' '[:lower:]')" = "$want" ]; then
            printf '%s\n' "$p"
            return
        fi
    done
    fail "release $version has no machine \"$1\" (--list shows them)"
}

# a GitHub API URL's text on stdout; REFLECTICON_GITHUB_TOKEN, if set, goes with it (to GitHub's own API
# only): GitHub limits calls without one per address, which shared CI machines can reach
fetch_text() {
    if [ -n "${REFLECTICON_GITHUB_TOKEN:-}" ]; then
        if [ "$get" = curl ]; then curl -fsSL -H "Authorization: Bearer $REFLECTICON_GITHUB_TOKEN" "$1"
        else wget -qO- --header="Authorization: Bearer $REFLECTICON_GITHUB_TOKEN" "$1"; fi
    elif [ "$get" = curl ]; then curl -fsSL "$1"
    else wget -qO- "$1"; fi
}

# a URL saved to a file; $3 = 1 to show progress
fetch_file() {
    if [ "$get" = curl ]; then
        if [ "${3:-0}" = 1 ]; then curl -fL --progress-bar -o "$2" "$1"; else curl -fsSL -o "$2" "$1"; fi
    else
        if [ "${3:-0}" = 1 ]; then wget -q --show-progress -O "$2" "$1"; else wget -q -O "$2" "$1"; fi
    fi
}

# download one archive and its .sha256 into $tmp, check it, and unpack it into $tmp/unpacked
fetch() {
    archive="$1-$version-Linux-x86_64.tar.gz"
    say "Downloading $archive"
    fetch_file "$base/$version/$archive" "$tmp/$archive" 1 || fail "could not download $archive"
    fetch_file "$base/$version/$archive.sha256" "$tmp/$archive.sha256" || fail "could not download $archive.sha256 to check it"
    want=$(awk '{ print $1; exit }' "$tmp/$archive.sha256")
    if command -v sha256sum >/dev/null 2>&1; then
        got=$(sha256sum "$tmp/$archive" | awk '{ print $1 }')
    else
        got=$(shasum -a 256 "$tmp/$archive" | awk '{ print $1 }')
    fi
    [ -n "$want" ] && [ "$want" = "$got" ] || fail "$archive does not match its published SHA-256; nothing was installed"
    say "  SHA-256 checked"
    mkdir -p "$tmp/unpacked"
    tar -xzf "$tmp/$archive" -C "$tmp/unpacked"
    rm -f "$tmp/$archive"
}

say() { printf '%s\n' "$*"; }
fail() { printf 'reflecticon install: %s\n' "$*" >&2; exit 1; }

main "$@"
