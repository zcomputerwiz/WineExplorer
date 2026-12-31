WINEEXPLORER ON A REAL COMPUTER

Part 1: measuring (about four minutes for each run)

1. Close other programs. Start measure.exe with a double click.
2. Leave the mouse and the keyboard alone until the message at the end.
3. The report is in the folder "results" beside the program.

Run it once in the normal session and once in the Wayland session. If you are
going to install a new version, run it before that as well: then the two can
be compared.

measure.exe writes 64 MB and 300 small files to this stick and removes them.
It does not write to other disks. The report has no names of the computer, its
users, its disks or its files. The last part has Linux's own messages about
graphics, USB and disks: have a look at them before you pass the report on.


Part 2: by hand

Write "ok" or what you saw behind each line.

USB
 [ ] A stick that is plugged in gets a drive letter and shows in My Computer:
 [ ] Files copied to it are there on another computer:
 [ ] Cancel in the middle of a large copy: no half file is left:
 [ ] Eject in its menu, then take it out: no message:
 [ ] A stick pulled out during a copy (one without important files): a
     message, and Windows Explorer goes on working:
 [ ] A card reader, a CD or a DVD, if there is one:

Other disks
 [ ] A second disk or a Windows partition shows in My Computer by itself:
 [ ] Its files can be opened:
 [ ] After a restart it has the same letter:

Desktop
 [ ] Drag files from a window to the desktop and back:
 [ ] Undo in the Edit menu after a folder was moved:
 [ ] Delete to the Recycle Bin, restore, empty:
 [ ] Copy into a folder that needs administrator rights: Windows Explorer
     asks, and "No" ends it without another message:
 [ ] A file with a long name without blanks in the first column: the name
     ends with "..." and nothing is off the screen:
 [ ] The same after another scale (Display Properties, Settings, Advanced):

Drive C and administrator rights
 [ ] Install a program into a folder in C:\ (not Program Files): it starts and
     can save its settings there:
 [ ] Run something as administrator: it sees your Downloads and the stick:
 [ ] A new folder in C:\: a second account sees it and can write in it:

Laptop
 [ ] Two fingers on the touchpad scroll, in both sessions:
 [ ] Close the lid, wait two minutes, open it: the picture, the sound and the
     network come back, in both sessions:

Wayland session
 [ ] Log off: the Welcome screen is back within a few seconds (how many?):
 [ ] Copy text and a picture between a Windows and a Linux program:

Programs, in both sessions
 [ ] Edge: resize it, open its menus, minimize it and bring it back:
 [ ] Calculator: the same:
 [ ] Copilot: the same, and type a line:
 [ ] Change the screen resolution and change it back:
 [ ] The volume keys:

If the screen stays black after a long time on another console (F3, then F7):
 log in on F3 and type
     journalctl -b -p warning > ~/f7.txt
 and keep that file.
