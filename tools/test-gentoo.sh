#!/bin/sh
# Installs Cheetah on a real Gentoo the way the README says, then checks what was installed.
# Runs as root inside a gentoo/stage3 container, with the portage tree in place and the source
# tree (a full git clone) at /src. CHEETAH_COMMIT is the commit to build.
set -ex
export MAKEOPTS="-j$(nproc)"
export FEATURES="getbinpkg -ipc-sandbox -network-sandbox -pid-sandbox"
getuto
eselect profile set default/linux/amd64/23.0/desktop
emerge -q --usepkg dev-vcs/git
git config --system --add safe.directory '*'

# the overlay, published and synced as it is from the web page
CHEETAH_REPO=file:///src sh /src/tools/make-gentoo.sh /tmp/web/gentoo.git
(cd /tmp/web && exec python3 -m http.server 8000 >/dev/null 2>&1) &
sleep 2
mkdir -p /etc/portage/repos.conf /etc/portage/package.accept_keywords
printf '[cheetah]\nlocation = /var/db/repos/cheetah\nsync-type = git\nsync-uri = http://127.0.0.1:8000/gentoo.git\nclone-depth = 0\nsync-depth = 0\n' > /etc/portage/repos.conf/cheetah.conf
echo 'x11-wm/cheetah-desktop ~amd64' > /etc/portage/package.accept_keywords/cheetah
emaint sync -r cheetah
# Gentoo's ready-built WebKit has this on; without it, it is compiled here, which takes hours
mkdir -p /etc/portage/package.use
echo 'net-libs/webkit-gtk:4.1 keyring' > /etc/portage/package.use/cheetah-test
emerge --usepkg --autounmask=y --autounmask-continue=y x11-wm/cheetah-desktop

# an update: a new commit on the published repository arrives with the next sync
CHEETAH_REPO=file:///src CHEETAH_COMMIT=0000000000000000000000000000000000000000 sh /src/tools/make-gentoo.sh /tmp/next /tmp/web/gentoo.git
rm -rf /tmp/web/gentoo.git
mv /tmp/next /tmp/web/gentoo.git
emaint sync -r cheetah
grep -q 'EGIT_COMMIT="0000000000' /var/db/repos/cheetah/x11-wm/cheetah-desktop/*.ebuild

cheetah-session --version
cheetah-session --check
cheetah-wm --version
useradd -m tester
su tester -c 'cheetah-lock --check'
grep -q "^exec /usr/bin/python" /usr/bin/cheetah-run

# the desktop itself, on a virtual screen: a picture of it and all that it said go to /out
[ -d /out ] || exit 0
echo 'x11-base/xorg-server xvfb' >> /etc/portage/package.use/cheetah-test
emerge --usepkg --autounmask=y --autounmask-continue=y x11-base/xorg-server
ls -d /var/db/pkg/gnome-base/librsvg-* /var/db/pkg/media-libs/glycin* /var/db/pkg/x11-libs/gdk-pixbuf-* > /out/packages.txt 2>&1 || true
chmod 777 /out
cat > /tmp/desktop.sh <<'END'
export HOME=/home/tester XDG_RUNTIME_DIR=/tmp/run CHEETAH_DRY_RUN=1 DISPLAY=:9
mkdir -p -m 700 $XDG_RUNTIME_DIR
Xvfb :9 -screen 0 1280x800x24 >/out/xvfb.log 2>&1 &
sleep 3
dbus-run-session -- cheetah-session >/out/session.log 2>&1 &
sleep 40
python3 -c 'import gi; gi.require_version("Gdk", "3.0"); from gi.repository import Gdk; w = Gdk.get_default_root_window(); Gdk.pixbuf_get_from_window(w, 0, 0, w.get_width(), w.get_height()).savev("/out/desktop.png", "png", [], [])'
ps -u tester -o args > /out/processes.txt
END
su tester -c 'sh /tmp/desktop.sh' || true
# into the job's own log too, which is readable where the files kept beside it are not
tail -n 200 /out/session.log /out/processes.txt /out/packages.txt
set +x
echo '--- desktop.png, base64 ---'; base64 /out/desktop.png; echo '--- end of desktop.png ---'
grep -q cheetah.shell /out/processes.txt || { echo 'The menu bar and Dock (cheetah-shell) are not running' >&2; exit 1; }
