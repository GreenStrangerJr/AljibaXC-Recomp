AljibaXC - a recompilation of Castlevania: The Dracula X Chronicles (portable)
==============================================================================

This folder is self-contained: copy it anywhere (also a USB stick). Nothing is
installed or written outside this folder.

How to play
  1. Put your own disc image of the game ({{RELEASES}}) into the "game"
     folder. Any file name works.
  2. Start AljibaXC.exe (Windows) or ./AljibaXC (Linux).

On Linux the program uses the system's Vulkan driver and Vulkan loader
(libvulkan.so.1): Mesa on AMD and Intel, or NVIDIA's driver. Every desktop
with a graphics driver has them, the Steam Deck included.

Folders and files
  game/          your disc image (.iso)
  saves/         your saves (saves/PSP/SAVEDATA/{{SAVE_FOLDER}})
  settings.ini   recompilation settings (framerate 30/60, window, filtering,
                 Symphony of the Night's music volume...)
  captures/      debug captures: screenshots, frame dumps and bug reports
  aljibaxc.log        what happened during the last start (Windows; send it along
                 with bug reports)

Controls (keyboard)
  W/A/S/D = D-pad, arrow keys = analog stick,
  J/K/L/I = Square/Cross/Circle/Triangle, U/O = L/R,
  Enter = Start, Space = Select,
  Alt+Enter = windowed / borderless. Gamepads work too.
  Debug mode (settings.ini [debug] debug_mode=1): F1 = settings overlay,
  F4 = object labels, F5 = pause/step, F9 = burst of 60 screenshots,
  F11 = frame dump, F12 = bug report.

This package contains no game data: the game runs from your own disc image.
It accepts only {{RELEASES}}.
Licenses: LICENSE.txt and the licenses folder. Source code: SOURCE.txt.
