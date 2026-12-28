#!/usr/bin/env python3
"""Writes the .desktop files for Cheetah's programs."""
import os, sys

OUT = sys.argv[1] if len(sys.argv) > 1 else os.path.join(os.path.dirname(__file__), "..", "data", "applications")
TEXT = "text/plain;text/x-log;text/markdown;text/css;text/csv;text/x-python;text/x-csrc;text/x-chdr;text/x-c++src;text/x-shellscript;application/x-shellscript;application/json;application/xml;text/xml;application/javascript;text/x-makefile;text/x-readme;"
IMAGE = "image/png;image/jpeg;image/gif;image/bmp;image/tiff;image/webp;image/svg+xml;image/x-icon;image/x-portable-pixmap;image/x-xpixmap;application/pdf;"
MEDIA = "audio/mpeg;audio/flac;audio/x-flac;audio/ogg;audio/x-vorbis+ogg;audio/opus;audio/x-wav;audio/wav;audio/mp4;audio/aac;video/mp4;video/x-matroska;video/webm;video/quicktime;video/x-msvideo;video/ogg;video/mpeg;application/ogg;"
ARCH = "application/zip;application/x-tar;application/x-compressed-tar;application/x-bzip-compressed-tar;application/x-xz-compressed-tar;application/x-zstd-compressed-tar;application/gzip;application/x-bzip;application/x-xz;application/x-7z-compressed;application/x-rar;application/vnd.rar;application/x-cpio;application/x-iso9660-image;"

# documents open in LibreOffice where it is installed; otherwise the next program that takes them
OFFICE = (("libreoffice-writer.desktop", "application/vnd.oasis.opendocument.text;application/vnd.openxmlformats-officedocument.wordprocessingml.document;application/msword;application/rtf;text/rtf;"),
          ("libreoffice-calc.desktop", "application/vnd.oasis.opendocument.spreadsheet;application/vnd.openxmlformats-officedocument.spreadsheetml.sheet;application/vnd.ms-excel;"),
          ("libreoffice-impress.desktop", "application/vnd.oasis.opendocument.presentation;application/vnd.openxmlformats-officedocument.presentationml.presentation;application/vnd.ms-powerpoint;"))

APPS = [  # id, name, generic, command, icon, categories, keywords, mime, extra
    ("Finder", "Finder", "File Manager", "cheetah-finder %U", "cheetah-finder", "System;FileManager;Core;", "files;folder;browse;", "inode/directory;x-scheme-handler/trash;", "NEWWIN"),
    ("Preferences", "System Preferences", "Settings", "cheetah-preferences", "cheetah-preferences", "Settings;DesktopSettings;", "settings;control;configure;", "", ""),
    ("Terminal", "Terminal", "Terminal Emulator", "cheetah-terminal", "cheetah-terminal", "System;TerminalEmulator;", "shell;command;prompt;", "", "NEWWIN"),
    ("TextEdit", "TextEdit", "Text Editor", "cheetah-textedit %F", "cheetah-textedit", "Utility;TextEditor;", "write;note;edit;", TEXT, "NEWWIN"),
    ("Preview", "Preview", "Image and PDF Viewer", "cheetah-preview %F", "cheetah-preview", "Graphics;Viewer;", "picture;photo;pdf;view;", IMAGE, ""),
    ("Player", "Player", "Media Player", "cheetah-player %U", "cheetah-player", "AudioVideo;Audio;Video;Player;", "music;movie;video;", MEDIA, ""),
    ("Calculator", "Calculator", "Calculator", "cheetah-calculator", "cheetah-calculator", "Utility;Calculator;", "math;sum;", "", "NEWWIN"),
    ("Clock", "Clock", "Clock", "cheetah-clock", "cheetah-clock", "Utility;Clock;", "time;", "", ""),
    ("Grab", "Grab", "Screenshot", "cheetah-grab", "cheetah-grab", "Utility;Graphics;", "screenshot;capture;screen;record;movie;video;", "", "GRAB"),
    ("Calendar", "Calendar", "Calendar", "cheetah-calendar %U", "cheetah-calendar", "Office;Calendar;", "event;appointment;date;reminder;caldav;agenda;", "text/calendar;x-scheme-handler/webcal;x-scheme-handler/webcals;", ""),
    ("Dictionary", "Dictionary", "Dictionary", "cheetah-dictionary %u", "cheetah-dictionary", "Office;Dictionary;", "word;meaning;define;thesaurus;synonym;spelling;", "x-scheme-handler/dict;", ""),
    ("ProcessViewer", "Process Viewer", "Task Manager", "cheetah-process-viewer", "cheetah-process-viewer", "System;Monitor;", "task;cpu;memory;kill;", "", ""),
    ("DiskUsage", "Disk Usage", "Disk Space Analyzer", "cheetah-disk-usage %f", "cheetah-disk-usage", "System;FileTools;", "disk;space;size;usage;storage;full;ncdu;treemap;", "", ""),
    ("Stickies", "Stickies", "Sticky Notes", "cheetah-stickies", "cheetah-stickies", "Utility;", "note;reminder;", "", ""),
    ("Sherlock", "Sherlock", "Find Files", "cheetah-sherlock", "cheetah-sherlock", "Utility;", "find;search;", "", "NEWWIN"),
    ("KeyCaps", "Key Caps", "Character Map", "cheetah-keycaps", "cheetah-keycaps", "Utility;", "unicode;symbol;accent;character;", "", ""),
    ("Characters", "Characters", "Character and Emoji Picker", "cheetah-characters", "cheetah-characters", "Utility;", "emoji;smiley;symbol;unicode;arrow;special;", "", ""),
    ("Photos", "Photos", "Photo Library", "cheetah-photos %U", "cheetah-photos", "Graphics;Photography;", "picture;album;import;camera;phone;library;", "x-content/image-dcf;", ""),
    ("Camera", "Camera", "Webcam", "cheetah-camera", "cheetah-camera", "AudioVideo;Video;Recorder;", "webcam;photo;booth;selfie;picture;movie;effects;", "", ""),
    ("Weather", "Weather", "Weather Forecast", "cheetah-weather", "cheetah-weather", "Utility;", "forecast;temperature;rain;sun;wind;", "", ""),
    ("Expander", "Expander", "Archive Utility", "cheetah-expander %F", "cheetah-expander", "Utility;Archiving;Compression;", "zip;tar;extract;unpack;", ARCH, ""),
    ("Launchpad", "Launchpad", "Application Launcher", "cheetah-launchpad", "cheetah-launchpad", "System;Core;", "apps;programs;launcher;start;", "", "SHELL"),
    ("HelpViewer", "Help Viewer", "Help", "cheetah-help-viewer", "cheetah-help-viewer", "Utility;Documentation;", "help;manual;guide;", "", ""),
    ("Welcome", "Welcome to Cheetah", "Welcome", "cheetah-welcome", "cheetah", "System;Documentation;", "tour;start;new;update;notes;", "", ""),
    ("About", "About This Computer", "System Information", "cheetah-about", "cheetah", "System;", "hardware;version;", "", ""),
]

os.makedirs(OUT, exist_ok=True)
for ident, name, generic, cmd, icon, cats, keys, mime, extra in APPS:
    s = "[Desktop Entry]\nType=Application\nName=%s\nGenericName=%s\nExec=%s\nIcon=%s\nTerminal=false\nCategories=%s\nKeywords=%s\nStartupWMClass=org.cheetah.%s\nStartupNotify=true\n" % (name, generic, cmd, icon, cats, keys, ident)
    if mime: s += "MimeType=%s\n" % mime
    if ident in ("About", "HelpViewer"): s += "NoDisplay=true\n"
    if extra == "SHELL": s = s.replace("StartupNotify=true", "StartupNotify=false") + "OnlyShowIn=Cheetah;\n"
    if extra == "NEWWIN": s += "Actions=new-window;\n\n[Desktop Action new-window]\nName=New Window\nExec=%s --new-window\n" % cmd.split()[0]
    if extra == "GRAB": s += "Actions=screen;window;selection;record;\n" + "".join("\n[Desktop Action %s]\nName=%s\nExec=cheetah-grab --%s\n" % (a, a.title(), a) for a in ("screen", "window", "selection", "record"))
    with open(os.path.join(OUT, "org.cheetah.%s.desktop" % ident), "w") as f: f.write(s)
with open(os.path.join(OUT, "cheetah-mimeapps.list"), "w") as f:
    f.write("# Default programs in a Cheetah session\n[Default Applications]\n")
    for ident, *_, mime, extra in APPS:
        for m in filter(None, mime.split(";")): f.write("%s=org.cheetah.%s.desktop\n" % (m, ident))
    for app, types in OFFICE: f.write("".join("%s=%s\n" % (m, app) for m in types.split(";") if m))
print(len(APPS), "desktop files")
