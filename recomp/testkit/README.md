# Test kit

`run_test.py` runs `AljibaXC` with full diagnostics and prints a short report.

    python run_test.py --host build/Release/AljibaXC.exe --boot BOOT.BIN --iso "game.iso"

- Headless by default: runs 3600 frames (one minute of game time), saves a
  screenshot halfway, the audio channels as WAV, the full log and `report.txt`
  in `test_run/`.
- `--window` plays it in the SDL window instead (controls in `recomp/README.md`).
- `--frames N` changes the length; `--extra ...` passes more options to the host.

Paste `report.txt` back for debugging; it lists how far the game got, why it
stopped, crash location (pc/ra), missing files, unimplemented calls, renderer
and audio statistics, and the thread table at exit.
