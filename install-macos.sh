#!/bin/sh
# Install Reflecticon on macOS in one go: download a release's macOS archive, check it against its
# published .sha256, and copy the plugins and apps where macOS and hosts look for them.
#
#   curl -fsSL https://raw.githubusercontent.com/joelanders/reflecticon/main/install-macos.sh | sh
#
# installs every machine from the newest release. Options go after `sh -s --` (run with --help to see
# them): machine names to install only those, --version for another release, --list for the machines.
#
# Why: the bundles are ad-hoc signed, not notarized. A browser download marks them quarantined, and
# macOS then refuses them until the mark is cleared (the release notes' xattr step, or the
# macsetup_remove_quarantine.command in each archive). curl adds no such mark, so nothing here needs
# clearing. This is only another way in: the archives and the steps by hand are unchanged.
#
# A bundle of the same name already installed is replaced; nothing else is touched, and nothing needs
# sudo. REFLECTICON_DOWNLOAD_BASE (default: the repository's release downloads) is for testing against
# archives kept elsewhere; with it, give --version and the machine names as the archives spell them.

set -eu

REPO="joelanders/reflecticon"

usage() {
    cat <<'EOF'
Install Reflecticon's macOS plugins (AU, VST3) and apps from a GitHub release.

  curl -fsSL https://raw.githubusercontent.com/joelanders/reflecticon/main/install-macos.sh | sh -s -- [options] [machines]

  (no machines)          every machine (the release's Reflecticon-All archive)
  DP2 DPPro ...          only these, as the archives name them, with or without "Reflecticon"
  --version TAG          that release (e.g. v0.6.0-alpha.1) instead of the newest
  --list                 list the release's machines and install nothing

Where things go (set the variable to change it):
  AU        ~/Library/Audio/Plug-Ins/Components   REFLECTICON_AU_DIR
  VST3      ~/Library/Audio/Plug-Ins/VST3         REFLECTICON_VST3_DIR
  apps      ~/Applications                        REFLECTICON_APP_DIR
EOF
}

# Everything runs from main(), called on the last line: a download of this script cut short runs nothing.
main() {
    au_dir=${REFLECTICON_AU_DIR:-$HOME/Library/Audio/Plug-Ins/Components}
    vst3_dir=${REFLECTICON_VST3_DIR:-$HOME/Library/Audio/Plug-Ins/VST3}
    app_dir=${REFLECTICON_APP_DIR:-$HOME/Applications}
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

    [ "$(uname -s)" = Darwin ] || fail "this installer is for macOS; the release page has the Windows and Linux steps"

    if [ -z "$version" ]; then
        [ -z "$base" ] || fail "with REFLECTICON_DOWNLOAD_BASE, give --version"
        say "Finding the newest release of $REPO..."
        version=$(curl -fsSL "https://api.github.com/repos/$REPO/releases?per_page=1" |
                  sed -n 's/^ *"tag_name": *"\([^"]*\)".*/\1/p' | head -n 1)
        [ -n "$version" ] || fail "could not get the newest release from GitHub (try again, or give --version)"
    fi
    say "Release $version"

    # the release's macOS archives by product (Reflecticon224, ReflecticonDP2, ..., Reflecticon-All)
    products=""
    if [ -z "$base" ]; then
        products=$(curl -fsSL "https://api.github.com/repos/$REPO/releases/tags/$version" |
                   grep -o "\"name\": *\"Reflecticon[^\"]*-$version-macOS\\.zip\"" |
                   sed "s/.*\"\\(Reflecticon[^\"]*\\)-$version-macOS\\.zip\"/\\1/") || true
        [ -n "$products" ] || fail "found no macOS archives in release $version"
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

    mkdir -p "$au_dir" "$vst3_dir" "$app_dir"
    # every archive unpacked: a folder per machine (Name.component, .vst3, .app), or the all-in-one's
    # AU/, VST3/ and Standalone/ folders
    find "$tmp/unpacked" -maxdepth 3 -type d \
        \( -name 'Reflecticon*.component' -o -name 'Reflecticon*.vst3' -o -name 'Reflecticon*.app' \) -prune -print |
        sort > "$tmp/bundles"
    n=0
    while IFS= read -r b; do
        case $b in
            *.component) dest=$au_dir ;;
            *.vst3) dest=$vst3_dir ;;
            *) dest=$app_dir ;;
        esac
        name=$(basename "$b")
        rm -rf "${dest:?}/$name"
        ditto "$b" "$dest/$name"
        xattr -cr "$dest/$name" 2>/dev/null || true   # nothing to clear after curl; for a copy that came another way
        say "  installed $dest/$name"
        n=$((n + 1))
    done < "$tmp/bundles"
    [ $n -gt 0 ] || fail "the archive held no plugins"

    # let hosts see new or changed Audio Units without logging out (macOS restarts it when asked)
    killall -9 AudioComponentRegistrar >/dev/null 2>&1 || true

    for old in "$au_dir/Reflexion224.component" "$vst3_dir/Reflexion224.vst3" "$app_dir/Reflexion224.app" /Applications/Reflexion224.app; do
        if [ -e "$old" ]; then
            say "Note: $old is the 224 under its old name. Remove it: hosts get confused by two copies of one plugin."
        fi
    done

    say ""
    say "Done: $n bundle(s) from $version. Restart your host, or rescan its plug-ins."
    say "Each plugin asks for your ROM files the first time it opens (the H910 needs none)."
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

# download one archive and its .sha256 into $tmp, check it, and unpack it into $tmp/unpacked
fetch() {
    archive="$1-$version-macOS.zip"
    say "Downloading $archive"
    curl -fL --progress-bar -o "$tmp/$archive" "$base/$version/$archive" ||
        fail "could not download $archive"
    curl -fsSL -o "$tmp/$archive.sha256" "$base/$version/$archive.sha256" ||
        fail "could not download $archive.sha256 to check it"
    want=$(awk '{ print $1; exit }' "$tmp/$archive.sha256")
    got=$(shasum -a 256 "$tmp/$archive" | awk '{ print $1 }')
    [ -n "$want" ] && [ "$want" = "$got" ] || fail "$archive does not match its published SHA-256; nothing was installed"
    say "  SHA-256 checked"
    mkdir -p "$tmp/unpacked"
    ditto -x -k "$tmp/$archive" "$tmp/unpacked"
    rm -f "$tmp/$archive"
}

say() { printf '%s\n' "$*"; }
fail() { printf 'reflecticon install: %s\n' "$*" >&2; exit 1; }

main "$@"
