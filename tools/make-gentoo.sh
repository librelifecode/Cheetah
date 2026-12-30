#!/bin/sh
# Writes the Gentoo overlay for the source tree as it is, as a git repository that can be served as
# plain files: Portage syncs it from the web page, next to the Debian repository.
#   make-gentoo.sh FOLDER [OLD]
# OLD is the address of the repository published before; the new one carries on from its history.
# CHEETAH_REPO and CHEETAH_COMMIT say what the ebuild builds (default: GitHub, the commit checked out).
# make-gentoo.sh --ebuild only prints the ebuild.
set -e
here=$(cd "$(dirname "$0")/.." && pwd)
src=$here/packaging/gentoo
repo=${CHEETAH_REPO:-https://github.com/librelifecode/Cheetah.git}
commit=${CHEETAH_COMMIT:-$(git -C "$here" rev-parse HEAD 2>/dev/null || echo HEAD)}
version=$(sed -n 's/^VERSION := *//p' "$here/Makefile")
# Commits after the version's tag are an update for apt (build-deb.sh: 1.5.0+r4), so for Portage
# too: 1.5.0-r4. A version that has a revision of its own counts on from it (1.4.6-r1 to 1.4.6-r1004).
for tag in "v$version-beta" "v$version"; do
    if git -C "$here" rev-parse -q --verify "refs/tags/$tag" >/dev/null; then
        since=$(git -C "$here" rev-list --count "$tag..HEAD")
        if [ "$since" != 0 ]; then
            case $version in
                *-r*) version=${version%-r*}-r$((${version##*-r} * 1000 + since)) ;;
                *) version=$version-r$since ;;
            esac
        fi
        break
    fi
done

work=$(mktemp -d)
trap 'rm -rf "$work"' EXIT

# The names of the Debian packages in one field of control.in; of "a | b", the first.
field() { sed -n "s/^$1: *//p" "$here/packaging/control.in" | tr ',' '\n' | sed 's/|.*//; s/(.*//; s/@SHLIBS@//; s/ //g; /^$/d'; }
# What build.yml installs to build with.
dev() { grep -oE '[a-z0-9][a-z0-9.+-]*-dev\b' "$here/.github/workflows/build.yml"; }

# Debian names on standard input, Gentoo ones out, sorted; $1 is the indent.
translate() {
    awk -v indent="$1" 'NR == FNR { if ($0 !~ /^[ \t]*(#|$)/) { name = $1; $1 = ""; to[name] = $0 } next }
        !($1 in to) { print "make-gentoo: packaging/gentoo/depends has no Gentoo name for " $1 > "/dev/stderr"; bad = 1; next }
        { n = split(to[$1], a, " "); for (i = 1; i <= n; i++) if (a[i] != "-") print indent a[i] }
        END { exit bad }' "$src/depends" - > "$work/atoms"
    LC_ALL=C sort -u "$work/atoms"
}

dev | translate "	" > "$work/depend"
{ dev; field Depends; } | translate "	" > "$work/rdepend"
field Recommends | translate "		" > "$work/recommended"
sed -e "s|@REPO@|$repo|" -e "s|@COMMIT@|$commit|" \
    -e "/^@DEPEND@$/{r $work/depend" -e 'd}' -e "/^@RDEPEND@$/{r $work/rdepend" -e 'd}' \
    -e "/^@RECOMMENDED@$/{r $work/recommended" -e 'd}' "$src/cheetah-desktop.ebuild.in" > "$work/ebuild"

if [ "$1" = --ebuild ]; then cat "$work/ebuild"; exit; fi
out=${1:?usage: make-gentoo.sh FOLDER [OLD]}

tree=$work/tree
if [ -z "$2" ] || ! git clone -q "$2" "$tree" 2>/dev/null; then git init -q "$tree"; fi
find "$tree" -mindepth 1 -maxdepth 1 ! -name .git -exec rm -rf {} +
pkg=$tree/x11-wm/cheetah-desktop
mkdir -p "$tree/profiles" "$tree/metadata" "$pkg/files"
echo cheetah > "$tree/profiles/repo_name"
printf 'masters = gentoo\nthin-manifests = true\n' > "$tree/metadata/layout.conf"
cp "$work/ebuild" "$pkg/cheetah-desktop-$version.ebuild"
cp "$src/metadata.xml" "$pkg/"
cp "$src/cheetah-lock.pam" "$pkg/files/"
git -C "$tree" add -A
git -C "$tree" diff --cached --quiet ||
    git -C "$tree" -c user.name=Cheetah -c user.email=cheetah@localhost commit -q -m "cheetah-desktop $version, $commit"

rm -rf "$out"
mkdir -p "$(dirname "$out")"
git clone -q --bare "$tree" "$out"
git -C "$out" remote remove origin
git -C "$out" repack -q -a -d
git -C "$out" update-server-info          # what lets git read it as plain files
rm -rf "$out/hooks"
