#!/bin/bash
# Install the XP shell's Linux application themes and icons (from themes/).
#   themes/install.sh [--dest DIR] [--remove]
# Without --dest the files go into /usr/share (with sudo when needed). --dest
# puts themes/ and icons/ under DIR without using sudo, for tests or a staged
# install. --remove removes the installed XP themes and icon theme.
set -euo pipefail
root=$(cd -- "$(dirname -- "$0")/.." && pwd)
dest=/usr/share
remove=no
while (($#)); do
    case $1 in
        --dest) dest=$(realpath -m -- "${2:?--dest needs a directory}"); shift 2 ;;
        --remove) remove=yes; shift ;;
        -h|--help) sed -n '2,/^set -euo/p' "$0" | sed '$d; s/^# \{0,1\}//'; exit 0 ;;
        *) printf 'Unknown option %s\n' "$1" >&2; exit 2 ;;
    esac
done
if [[ $dest == /usr/share ]]; then
    as_root() { if [[ $EUID -eq 0 ]]; then "$@"; else sudo "$@"; fi; }
else
    as_root() { "$@"; }
fi

# The names session/theme.c selects. Keep them in sync with session/theme.h.
theme_names=(win4wine-xp-luna win4wine-xp-classic)
icon_name=win4wine-xp-icons

if [[ $remove == yes ]]; then
    for name in "${theme_names[@]}"; do
        as_root rm -rf "$dest/themes/$name"
    done
    as_root rm -rf "$dest/icons/$icon_name"
    printf 'Removed the XP Linux application themes and icons from %s\n' "$dest"
    exit 0
fi

install_theme() {
    local source=$1 target=$2
    [[ -f $source/gtk-3.0/gtk.css ]] || { printf 'Missing theme files in %s\n' "$source" >&2; exit 1; }
    as_root rm -rf "$target"
    as_root mkdir -p "$(dirname "$target")"
    as_root cp -a "$source" "$target"
    as_root chmod -R a+rX "$target"
}

install_theme "$root/themes/luna/blue" "$dest/themes/win4wine-xp-luna"
install_theme "$root/themes/native" "$dest/themes/win4wine-xp-classic"

# Build the Luna icon theme in a staging directory: the raw images and
# index.theme from xfce-winxp-tc, plus the freedesktop alias symlinks its
# mappings describe (tools/bldutils/bldmaps/bldmaps.py).
staging=$(mktemp -d)
trap 'rm -rf -- "$staging"' EXIT
icons=$staging/$icon_name
mkdir -p "$icons"
cp -a "$root/icons/luna/res" "$icons/res"
cp -a "$root/icons/luna/index.theme" "$icons/index.theme"
icons=$(realpath -m -- "$icons")
sizes=()
for size_path in "$icons"/res/*x*; do
    [[ -d $size_path ]] && sizes+=("$(basename "$size_path")")
done
declare -A made_dirs=()
while IFS= read -r line || [[ -n $line ]]; do
    line=${line%$'\r'}
    [[ -n $line ]] || continue
    destination=${line%%-->*}
    source=${line#*-->}
    # Trim the spaces around the source name, as bldmaps.py does.
    source=${source#"${source%%[![:space:]]*}"}
    source=${source%"${source##*[![:space:]]}"}
    # How many directories to go up from the link to the theme root.
    slashes=${destination//[!\/]/}
    up="../"
    for ((i = 0; i < ${#slashes}; i++)); do up+="../"; done
    if [[ $destination == *-symbolic ]]; then
        [[ -e $icons/res/svg/$source.svg ]] || continue
        if [[ $destination == */* ]]; then
            output_dir="$icons/symbolic/${destination%/*}"
        else
            output_dir="$icons/symbolic"
        fi
        if [[ -z ${made_dirs[$output_dir]+x} ]]; then
            mkdir -p "$output_dir"
            made_dirs[$output_dir]=1
        fi
        ln -sfn -- "${up}res/svg/$source.svg" "$icons/symbolic/$destination.svg"
        continue
    fi
    if [[ $destination == */* ]]; then
        destination_dir=${destination%/*}
    else
        destination_dir=
    fi
    for size in "${sizes[@]}"; do
        [[ -e $icons/res/$size/$source.png ]] || continue
        output_dir="$icons/$size${destination_dir:+/$destination_dir}"
        if [[ -z ${made_dirs[$output_dir]+x} ]]; then
            mkdir -p "$output_dir"
            made_dirs[$output_dir]=1
        fi
        ln -sfn -- "${up}res/$size/$source.png" "$icons/$size/$destination.png"
    done
done < "$root/icons/luna/mappings"
as_root rm -rf "$dest/icons/$icon_name"
as_root mkdir -p "$dest/icons"
as_root cp -a "$icons" "$dest/icons/$icon_name"
as_root chmod -R a+rX "$dest/icons/$icon_name"
if command -v gtk-update-icon-cache >/dev/null 2>&1; then
    as_root gtk-update-icon-cache -q -t -f "$dest/icons/$icon_name" 2>/dev/null || true
fi
printf 'Installed XP Linux application themes and icons into %s\n' "$dest"
