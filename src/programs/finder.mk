PKGS_finder := gtksourceview-4 gio-unix-2.0 zlib liblzma gstreamer-1.0 gstreamer-video-1.0 gstreamer-pbutils-1.0 gstreamer-tag-1.0 libsoup-3.0
LIBS_finder := sidebar canvas lists actions window desktop info quicklook lookinto peek model ops archives packed pictures images wallpaper appdb iconthemes viewer textcode media movie
# -lbz2 by name: not every system has a bzip2.pc (Gentoo and Ubuntu do not)
SYSLIBS_finder := -lbz2
