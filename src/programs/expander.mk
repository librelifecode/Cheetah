PKGS_expander := gio-unix-2.0 zlib liblzma
LIBS_expander := ops archives packed
# -lbz2 by name: not every system has a bzip2.pc (Gentoo and Ubuntu do not)
SYSLIBS_expander := -lbz2
