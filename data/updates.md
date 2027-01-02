# Update notes

The welcome window shows these under What's New, the first one on top. Add a heading that starts
with ## for each update, above the others, and a line that starts with - for each change. Plain text
only, and nothing before the first heading is shown.

## After version 1.5.2

- Launchpad opens as soon as you press its key, including the first time after logging in, and its animation is smoother. The desktop gets the picture and the icons ready beforehand.
- LibreOffice Draw, Math, Base and the Start Center now have icons in the same style as Writer, with both Cheetah's icons and an added Mac set. Drawing, formula and database files got matching icons too.
- Cheetah is now built for 64-bit ARM computers too, such as the Raspberry Pi 5, and comes from the same Debian repository. The README says how to set it up.
- New windows can open on your main screen whichever screen the pointer is on: System Preferences, Windows, Open new windows on. This also covers programs that remember being on another screen.

## Version 1.5.2

- Each mouse, trackpad and TrackPoint can have its own tracking speed. System Preferences, Mouse, shows a slider for each one when more than one is connected.
- Pictures of the screen are now saved in Pictures/Screenshots, with a capital S. The old screenshots folder is renamed at your next login, with its pictures.
- Buttons in question dialogs, such as the one asking to blank a disc, are round at both ends again. Some had one end cut off square.
- Desktop and Finder thumbnails of downloaded pictures no longer stay half grey. Ones that were already broken are made again by themselves.
- Finder: when merging folders, it now asks about items that are already there in name order.
- Calendar and the programs that read dates: fixed a memory mistake when looking up a time zone.
- Gentoo: the Dock and menu bar could be missing, because the clipboard history crashed the program that draws them. Fixed.

## Version 1.5.1

- Calculator, TextEdit, Terminal and Grab open about twice as fast and use less memory.
- TextEdit: the Escape key now closes the find bar.
- System Preferences is now a compiled program, so it opens faster and uses less memory. Your settings stay as they were.
- Cheetah can now be installed on Gentoo, from its own overlay. It is updated with every Debian update. The README says how to add it.

## Version 1.5.0

- Signal, Chrome, VS Code and other programs like them can use your keyring again. Log out and back in after updating.
- Cheetah Help no longer opens as a blank white page on computers with some graphics drivers, such as NVIDIA's.
- A picture opened from Photos: Previous and Next in Preview, and the Left and Right keys, now go through the pictures in the order Photos shows them.
- Windows now have an animation when they close. Choose Fade Out, Shrink, Fall Away, Switch Off or No Effect in System Preferences, Dock, "Close windows with".

## Version 1.4.9

- Windows grow and shrink smoothly when you maximize, restore or snap them to a side.
- Player goes straight to the video view when you open a video, without showing the music view first.
- Videos open about a second sooner on computers with an NVIDIA card: the processor now decodes them where it can.

## Version 1.4.8

- Calendar, Player, Stickies, Characters, Help Viewer, Sherlock and Expander are now compiled programs, so they start faster. Your events, notes, bookmarks and settings stay as they were.
- Finder, Preferences has a "Show the sidebar" box.

## Version 1.4.7

- The Finder has a sidebar with your disks, folders and favourites. Drag a folder onto it to make it a favourite; View, Show Sidebar hides it.
- The Finder has tabs: Ctrl-T opens one, Ctrl-Tab goes to the next, Ctrl-W closes it. Add to Favourites has moved to Ctrl-Shift-T.
- The Filter box in a Finder window shows only the names with what you type in them (Ctrl-Shift-F).
- Night light: warmer colours in the evening, in System Preferences, Displays.
- Your windows come back when you log in again. Untick "Reopen windows when logging back in" when you log out if you would rather start empty.
- Preview can mark up pictures with arrows, highlights and text: the Markup button, or Ctrl-Shift-A.
- New: Disk Usage shows what takes up the room on a disk. Look at your folders as rings, boxes or bubbles, coloured by folder or by kind of file, and click to go into one. Beside it are lists of the folder's contents, the largest files and the kinds of file. What you do not need can be moved to the Trash from there.

## Version 1.4.6-r1

- Player has a setting, in Player, Preferences: Remember your place in videos. With it on, a video you open again goes on from where you left it. It is off until you turn it on.
- Bookmarks keep the video only, no longer how far you were in it.

## Version 1.4.6

- Player has bookmarks: Bookmarks, Add Bookmark (Ctrl-D) keeps a video, and how far you were in it.
- Player plays DVDs and Blu-ray discs: File, Play Disc, or open an .iso image or drop a disc's folder on it. Chapters, other titles, sound tracks and subtitles can be chosen; disc menus are not shown. Protected discs need libdvdcss2 (DVD) or your own keys (Blu-ray), which Cheetah does not bring, and many Blu-ray discs will not play.
- The Dock shows a mark for each open window of a program. Rest the pointer on its icon to see the windows, and click one to bring it forward.
- Launchpad: the right button can put a program on the desktop, and open its .desktop file for editing.
- Preview: drag a picture to the desktop to copy it there, or into a window that takes files.
- Photos has Not in an Album at the left, and the right-click menu says Add to Favourites or Remove from Favourites.
- Fixed: a disc or drive you plugged in could be hidden under another icon on the desktop.
- Fixed: animated GIFs stood still in Preview.

## Version 1.4.5-r1

- Preview is now a compiled program too, written in C++ instead of Python. It looks and works as before, opens sooner and uses less memory: about 16 MB instead of 26 for a picture, and 18 instead of 27 for a PDF document.
- Fixed: exporting a page of a PDF document as a picture did nothing after you had chosen a name.

## Version 1.4.5

- The Finder, the desktop, Photos, Process Viewer and Welcome are now compiled programs, written in C++ instead of Python. They look and work as before, open sooner and use less memory: the Finder and Process Viewer about half as much.
- Before it goes ahead, Reload Desktop also checks that the libraries these programs need are there, and names any that is missing.

## Version 1.4.4

- Previous and Next in Preview, its sidebar and its slideshow go through a folder in the order in which the Finder sorts it: by name, date, size or kind, and in the same direction. Sort differently in the Finder and an open Preview follows.
- Player plays videos from YouTube and many other sites: File, Open Video Page, and paste the address of the page. A page with a list of videos fills the playlist. This needs the program yt-dlp, and the sites change so often that YouTube may need a newer one than Debian's stable release has; Cheetah Help says how to get it.
- Open Location in Player, for the address of a music or video file on the web, fills in the address you copied, and passes pages of YouTube and the like on to yt-dlp by itself.
- Fixed: jumping to another place in a video or song from the web could stop it.

## Version 1.4.3

- Fixed: Reload Desktop said that the Cheetah theme is missing, and did nothing.
- If a reload cannot go ahead, the message says why, that nothing was changed, and what to do.
- With Mac icons, your default web browser has a compass for its icon, in the Dock, Launchpad and everywhere else. It moves along when you choose another browser in Default Programs, and Cheetah's own icons leave the browser's icon as it is.

## Version 1.4.2

- Reload Desktop in the paw menu starts the desktop again, for instance after an update, without logging out. Your programs, windows, clipboard and missed notifications stay.
- Launchpad: Ctrl-click several programs and drag them onto another to group them, or choose Move to Folder with the right button. Dropping one icon on another is easier too.
- Snap to Grid keeps the icons on the desktop in rows. It is in the desktop's own menu, in View and in the Desktop pane.
- The Finder remembers how you sort, and in which direction, after its windows are closed.
- Player has Language and Subtitles menus. They switch while the movie plays, and subtitles can be turned off, also with the S key.
- Ctrl-click a program in the Dock to open a new window of it.
- Print Screen takes a picture of the part you drag over, Ctrl-Print Screen of the window in front. Pictures are saved in the Screenshots folder inside Pictures; System Preferences, Shortcuts, can choose another.
- The sleep button puts the computer to sleep, also while the screen is locked.
- Fixed: a faint square around the yellow help tags that appear when the pointer rests on something.
- Icon themes from GitHub cover Cheetah's new programs as well. Themes you added before catch up by themselves the next time you log in, so there is no need to add them again.
- Photos takes its icon from the theme too, where the theme has one that fits.
- Fixed: the arrows on scroll bars are sharp, and no longer too big for their buttons.

## Version 1.4.1

- The power button asks before the computer shuts down. System Preferences, Energy Saver, can make it sleep, shut down at once or do nothing instead.
- A bell in the menu bar lists the notifications you missed. Click one to open it. Do Not Disturb puts new ones there instead of throwing them away.
- Dark mode reaches browsers, newer GNOME programs and Flatpaks that follow the desktop's light or dark setting. They change at once.
- Super-Space finds your files and works out sums such as 12*7 or 20% of 80. Return copies the answer.
- Replace in the Finder puts the old file in the Trash, and Undo brings it back, also after merging folders.
- New program: Photos keeps your pictures in one library, with albums, search and a slideshow, and imports them from a camera, a phone, a card or a folder.
- New program: Characters finds emoji, symbols and letters by name and puts them in the program you were using: Super and the full stop key.
- New program: Weather shows the next hours and days for the cities you choose. It asks before it contacts Open-Meteo, the service it uses.
- New program: Camera takes pictures, four in a row and movies with your webcam, with effects.
- TextEdit and Stickies underline misspelled words. Click one with the right button for suggestions.
- With more than one display, the menu bar and the Dock can be on all of them, and each display can have its own size. System Preferences, Displays.
- Default Programs has a button that makes Cheetah's own programs the ones that open your files. Your web browser and mail program stay.
- Fixed: Super-Space opens again after you closed it with Return, and the Dock's window gets smaller again after it has grown.

## Version 1.4.0

- Six more colours beside Blue and Graphite: Purple, Pink, Red, Orange, Green and Teal, each with a desktop picture to match. System Preferences, General, Appearance.
- The fine lines on windows, menus and the Dock can be turned off, just below that.
- The Desktop pane has a wallpaper folder: choose your own, and its pictures are offered first and used by Change picture.
- The Dock size has a Reset to Default button.
- This window welcomes you when Cheetah starts, and tells you what is new after an update. Untick the box below to keep it from opening; it stays in the paw menu.
- Cheetah's icons are all its own drawings now.
- Any icon theme on GitHub can take their place: System Preferences, General, Add… beside Icons. One click in this window fetches the Mac OS X Cheetah icons and switches to them.
- Many more icons switch along with a theme, the hard disks on the desktop among them. If you added a theme before, add it once more to get them.
- Menus have round corners, drop-down arrows are sharp, and default buttons no longer pulse.

## Version 1.3.2

- Updates arrive with your usual apt upgrade, from Cheetah's own Debian repository.
- The desktop can hide .desktop files.
- Program drop-downs no longer list everything twice.

## Version 1.3.1

- The menu bar no longer comes up blank beside programs that share their menus.
- Shift+F1 and Shift+F2 change the volume.

## Version 1.3.0

- New: Quick Look, Exposé, screen recording, clipboard history, Calendar and Dictionary.
- Player is new inside, and the other programs are faster.
