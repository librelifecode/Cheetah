# Cheetah

A small, complete desktop for Debian and Gentoo, with the look and feel of the first Mac OS X.
It covers what Xfce covers, runs on X11, and is about 50,000 lines of C, C++ and Python you can read.

**Version 1.5.2, beta.** Expect rough edges. It is installed beside your present desktop, so you can
go back to that one at any time.

[Install](#install) · [What is in it](#what-is-in-it) · [Keys](#keys) · [Settings](#settings) ·
[If something goes wrong](#if-something-goes-wrong) · [Working on it](#working-on-it)

![The desktop, with the Finder, a preferences pane and the Calculator](docs/screenshot.png)

And in dark mode:

![The same desktop in dark mode](docs/screenshot-dark.png)

Watch the ad (56 seconds, with sound). **Warning: it has bright flashes and fast movement.**

[![The Cheetah name and paw, from the end of the ad. Click to go to the video.](docs/ad-poster.jpg)](https://librelifecode.github.io/Cheetah/#ad)

The "old school icons" in the ad are an optional [icon theme](#icon-themes) by B00merang Artwork, not part of Cheetah.

All artwork, the icons included, is original, drawn by the scripts in `tools/` and under this
project's licence. This project has nothing to do with Apple.

## Highlights

- A compositing window manager of its own, with soft shadows, sheets, the genie effect, workspaces and tiling.
- A menu bar shared by all programs, a magnifying Dock and a full-screen Launchpad.
- The Finder, with icon, list and column views, Quick Look, undo, archives and picture conversion.
- Exposé, screen recording and a clipboard history.
- Calendar, which keeps in step with CalDAV servers, and a Dictionary.
- Photos, with albums and import from cameras and phones; Camera, Weather and an emoji and character picker.
- The menu bar and Dock on every display if you like, and a size of its own for each display.
- System Preferences with 24 panes, light or dark, in eight colours, with or without the pinstripes.
- Its own session, lock screen, screen savers, notifications and everyday applications.

## Install

You need Debian 13 (trixie) or newer, or [Gentoo](#gentoo), using an X11 session.

### From the Debian repository (recommended, 64-bit Intel, AMD and ARM)

Add the repository once:

    sudo install -d -m 755 /etc/apt/keyrings
    sudo wget -O /etc/apt/keyrings/cheetah.gpg https://librelifecode.github.io/Cheetah/apt/cheetah.gpg
    printf 'Types: deb\nURIs: https://librelifecode.github.io/Cheetah/apt\nSuites: beta\nComponents: main\nArchitectures: %s\nSigned-By: /etc/apt/keyrings/cheetah.gpg\n' "$(dpkg --print-architecture)" | sudo tee /etc/apt/sources.list.d/cheetah.sources

Then `sudo apt update && sudo apt install cheetah-desktop`. Updates arrive with your usual `apt upgrade`;
choose Reload Desktop in the paw menu afterwards, and there is no need to log out.
The [web page](https://librelifecode.github.io/Cheetah/) has the same steps.

### Raspberry Pi

Cheetah runs on a Raspberry Pi 3 or newer with the 64-bit Raspberry Pi OS based on Debian 13 (trixie).
Add the repository and install it as above. Raspberry Pi OS uses Wayland and Cheetah needs X11, so then:

1. Run `sudo raspi-config`, choose Advanced Options, Wayland, then X11, and finish.
2. Make Cheetah the session that starts, and restart:

       sudo sed -i -E 's/^#?(user-session|autologin-session)=.*/\1=cheetah/' /etc/lightdm/lightdm.conf
       sudo reboot

To go back to the Raspberry Pi desktop, choose X11 or Labwc in `raspi-config` again and restart.

### From the release package (64-bit Intel, AMD and ARM)

Download `cheetah-desktop_1.5.2_amd64.deb` from the
[releases page](https://github.com/librelifecode/Cheetah/releases) (for ARM the file ends in `_arm64.deb`, in releases
after 1.5.2), then, in the folder it is in:

    sudo apt install ./cheetah-desktop_1.5.2_amd64.deb

Log out and choose **Cheetah** on the login screen. Your present desktop stays installed and
untouched; choose it again there whenever you like.

To remove Cheetah: `sudo apt remove cheetah-desktop`.

### From source

    sudo apt install build-essential pkg-config desktop-file-utils libx11-dev libxext-dev \
      libxrender-dev libxcomposite-dev libxdamage-dev libxfixes-dev libxrandr-dev libxi-dev \
      libcairo2-dev libpango1.0-dev libglib2.0-dev libgtk-3-dev libgtksourceview-4-dev libvte-2.91-dev \
      libgstreamer1.0-dev libgstreamer-plugins-base1.0-dev libsoup-3.0-dev zlib1g-dev libbz2-dev liblzma-dev \
      libxml2-dev libwnck-3-dev libicu-dev libwebkit2gtk-4.1-dev
    make deb
    sudo apt install ./dist/cheetah-desktop_1.5.2_*.deb

`make install PREFIX=/usr/local` and `make uninstall` work too, but do not install the
[programs it needs](packaging/control.in).

### Gentoo

Cheetah has its own overlay, published with every update from the same source as the Debian package.
With `dev-vcs/git` installed, add it once, as root:

    mkdir -p /etc/portage/repos.conf /etc/portage/package.accept_keywords
    printf '[cheetah]\nlocation = /var/db/repos/cheetah\nsync-type = git\nsync-uri = https://librelifecode.github.io/Cheetah/gentoo.git\nclone-depth = 0\nsync-depth = 0\n' > /etc/portage/repos.conf/cheetah.conf
    echo 'x11-wm/cheetah-desktop ~amd64' > /etc/portage/package.accept_keywords/cheetah

Then:

    emaint sync -r cheetah
    emerge --ask --autounmask --autounmask-continue x11-wm/cheetah-desktop

Updates arrive with `emaint sync -a` and your usual `emerge -uDN @world`. The `recommended` USE flag,
on by default, brings what the Debian package recommends; turn it off for a smaller install.
Without systemd, run `elogind` for sleep, restart and shut down.

### Try it first

To run it in a window, without installing: get the build packages above and the programs Cheetah
[depends on](packaging/control.in), then `sudo apt install xserver-xephyr` and `make run`.
It has its own settings there, and sleep, restart and network changes are only pretended.

## What is in it

| Instead of | Cheetah has |
|---|---|
| xfwm4 | `cheetah-wm`: window manager and compositor with shadows, sheets, the genie effect, Exposé, workspaces, tiling, live resizing |
| xfce4-panel | the menu bar, with the front program's menus, status items and tray icons; and the magnifying Dock |
| xfdesktop, Thunar | the Finder: icons, lists and columns, a sidebar, tabs, a filter box, Quick Look, Trash, undo, disks and servers, renaming many files; archives in ZIP, 7-Zip and tar (gzip, bzip2, xz, Zstandard), with passwords, and a look inside them; pictures converted to PNG, JPEG, WebP, TIFF and more from the menu |
| xfce4-settings | System Preferences, 24 panes, light or dark, from displays and sound to printers, Bluetooth, sharing and universal access, with search and a toolbar you arrange |
| xfce4-session, light-locker | `cheetah-session` and `cheetah-lock`: login, autostart, reopening windows, idle, sleep, screen savers, lock screen; night light in the window manager |
| xfce4-notifyd, polkit agent | notifications and administrator password dialogs, built in |
| appfinder, whiskermenu | Launchpad (F4, the Dock or a hot corner): every program in pages of big icons, with folders, search and several moved at once; Sherlock and the launcher (Super+Space) |
| mousepad, terminal, ristretto, parole, a PDF viewer | TextEdit, Terminal; Player for music (playlists, gapless, shuffle, visualizer) and movies (full screen, languages, subtitles, frame by frame), from your disks, from an address on the web, or from pages such as YouTube's through yt-dlp; Preview for pictures (desktop picture, size, colour, markup with arrows, highlights and text, export to other formats) and PDF documents (every page in one scroll, thumbnails, search, copying text) |
| taskmanager, baobab, screenshooter, xarchiver | Process Viewer, Disk Usage (what fills your disks, as rings, boxes or bubbles), Grab (pictures and movies of the screen), Expander (expand, or browse an archive and take out only what you need) |
| orage, gnome-calendar | Calendar: day, week and month, repeating events, reminders, CalDAV accounts (Nextcloud, Fastmail, iCloud, Posteo, your own), subscriptions and `.ics` files |
| xfce4-dict | Dictionary: installed dictionaries and thesaurus, or a server such as dict.org if you allow it |
| clipman | clipboard history, with text, pictures and files |
| shotwell | Photos: a library with albums, favourites, search and a slideshow; import from cameras, phones, cards and folders, without taking the same picture twice |
| cheese | Camera: pictures, four in a row and movies from a webcam, with effects |
| gnome-characters | Characters: emoji, symbols and letters by name, typed into the program you were using |
| gnome-weather | Weather: now, the next hours and days for the cities you choose, from Open-Meteo, once you allow it |
| and more | Calculator, Clock, Stickies, Key Caps, and Help Viewer for the help (F1 in any Cheetah program) |

Debian's own tools fill in the rest, and in Cheetah they go by the names a Mac of 2001 gave them:
Disk Utility (gnome-disk-utility), Console (gnome-logs), System Profiler (hardinfo2), Network Utility
(gnome-nettool), Print Center (system-config-printer), Image Capture (simple-scan), Address Book
(gnome-contacts) and Chess, with icons drawn to match. Other desktops still show their usual names.
The package recommends all of them; leave out what you don't want. For office documents, the package
only suggests LibreOffice, so that installing Cheetah does not remove Apache OpenOffice.
No web browser or mail program is chosen for you: install the ones you like, and pick them in
System Preferences, under Default Programs.

Menus of GTK 3 and Qt programs move to the menu bar when `appmenu-gtk3-module` (recommended by the
package) or Qt's own support is there. Programs that offer no menus keep them in their windows.

## Keys

| | |
|---|---|
| Super+Space | open a program or file, or work out a sum (Return copies the answer) |
| Super+E | Finder |
| Ctrl+Alt+T | Terminal |
| Super+D | show the desktop |
| F4 | Launchpad |
| F9 | Exposé: all windows; with Shift, those of the program in front |
| Super+Tab | switch programs |
| Super+W, Super+Q, Super+M, Super+H | close, quit, minimize, hide |
| Super+arrows | zoom, restore, tile left and right |
| Super+Shift+3, 4, 5 | picture of the screen, a selection, a window |
| Print Screen | picture of a part you drag over; with Ctrl, of the window in front; with Shift, of the screen |
| Super+Shift+6 | record the screen, or stop |
| Super+V | clipboard history |
| Super+Shift+D | look up the selected word in Dictionary |
| Super+. | emoji and special characters |
| Space, in the Finder | Quick Look |
| Super+Alt+Esc | Force Quit |
| Super+L | lock |
| Ctrl+Alt+Del | log out |
| Ctrl+Alt+arrows | change workspace; add Shift to carry the window along |

All can be changed in System Preferences, under Shortcuts, where you can also add your own commands.
Double-click a title bar to minimize the window; `Super` and a drag moves a window from anywhere in it.

## Settings

System Preferences writes `~/.config/cheetah/cheetah.conf`. It is a plain text file, and changes to it
work at once. [`data/etc/cheetah.conf`](data/etc/cheetah.conf) lists every key with its default, and a
copy in `/etc/xdg/cheetah/` sets them for everyone. `man cheetah` describes the commands.

### Welcome window

It opens when Cheetah starts, with a short tour, a few choices and the update notes, until you untick
"Open this window when Cheetah starts" in it or in System Preferences, under Login Items. The paw menu
always has it. The notes are in [`data/updates.md`](data/updates.md): add a heading at the top for each update.

### Icon themes

Any icon theme on GitHub can take the place of Cheetah's icons: in System Preferences, under General,
click Add… beside Icons and enter the address of its page. For a theme kept in a folder of a larger
project, enter the address of that folder. Cheetah downloads it into `~/.local/share`, keeps only its
PNG and SVG pictures, and uses its own icons for whatever the theme lacks. Add it again to
update its pictures; new programs of Cheetah get their icons from it at the next login.

With a set of Mac icons (one with macOS or OS X in its name), the default web browser gets the set's Safari
icon, or a compass drawn for Cheetah if it has none.

The welcome window has a button that does this for one theme, Mac OS X Cheetah by B00merang Artwork,
whose page states no licence. Nothing is downloaded until you press it.

These themes are not part of Cheetah and have licences of their own. Check that you may use the one you add.

## Good to know

- It is an **X11** desktop. It does not run on Wayland.
- On a very slow or remote display, untick "Use transparency, shadows and smooth effects" in System
  Preferences, under Windows. Everything still works, with plain corners and no shadows.
- The lock screen checks passwords with PAM. It refuses to lock if it could not let you in again.
  Look with `cheetah-lock --check`.
- Press F1 in any Cheetah program for the help.

## If something goes wrong

- **A program does not answer:** press Ctrl+Alt+Esc (or Super+Alt+Esc), choose it and click Force Quit.
- **The menu bar, Dock or desktop disappears:** the session starts them again within a few seconds.
- **Windows look wrong or feel slow:** switch off window effects in System Preferences, under Windows.
- **The lock screen is stuck:** Ctrl+Alt+F3 gives you a text login, and `pkill -USR1 cheetah-lock`
  there opens the lock screen again.
- **To read the messages:** look in `~/.xsession-errors`, or run `journalctl --user`.

When reporting a problem, say which Debian version you use and include what those messages say.

## Working on it

    src/wm/          window manager and compositor (C: Xlib, XRender, cairo)
    src/tray/        host for old-style tray icons (C)
    src/lock/        lock screen and screen savers (C)
    src/programs/    Finder, Photos, Preview, Player, Calendar, Stickies, Expander, Sherlock, Characters,
                     Help Viewer, Process Viewer, Disk Usage, Welcome, Calculator, TextEdit, Terminal, Grab
                     and System Preferences (C++ and GTK 3)
    cheetah/         everything else (Python and GTK 3), and the Python originals of those, parts of which the menu bar still uses
      shell/           menu bar, Dock, notifications, dialogs
      finder/ prefs/ apps/
      session.py config.py ui.py
    data/            icons, GTK themes, wallpapers, desktop entries, defaults
    tools/           the scripts that draw and write data/
    tests/           make check; native/ has the tests of the C++ programs

Say what is new for the people who use it in `data/updates.md`; the welcome window shows it after the update.

`make` builds, `make check` checks the sources and runs the tests (it needs a display),
`make assets` draws the artwork again. Icons are drawn in `tools/gen_icons.py`; please don't add any
from elsewhere.

GitHub builds the package on every push to `main` and publishes it to the Debian repository and, as an
ebuild of the same commit, to the Gentoo overlay (`tools/make-gentoo.sh`; a new Debian dependency needs
its Gentoo name in `packaging/gentoo/depends`); pushing an
annotated `v*` tag also makes a release, with the tag's message as its notes.

## Licence

MIT, see [LICENSE](LICENSE).
