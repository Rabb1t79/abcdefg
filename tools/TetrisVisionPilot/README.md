# Tetris Vision Pilot (standalone Windows build)

This is the separately supplied single-file C++ Win32 application. It is kept
independent from the TO-P Bot project.

## Build validation

The Windows workflow builds the GUI executable with the MSVC x64 toolchain and
runs a native smoke test covering tetromino initialization, legal placement
enumeration, policy selection, and score-driven model updates.

## Run

1. Extract the ZIP into a writable folder.
2. Start \`TetrisVisionPilot.exe\`.
3. Select the game window and frame the full 10×20 board.
4. Test recognition before starting automatic control.
5. The app stores its INI/model/log/CSV files beside the executable.

F8 is the emergency stop hotkey while the bot is active.

The CI smoke test validates compilation and startup-independent logic. It does
not replace an interactive test against the user's TO-P game window.
