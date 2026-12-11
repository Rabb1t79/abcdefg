# TOP Official AI Takeover Controller

A version-locked Win32/x86 controller for the user's authorized local copy of Tetris Online Poland CHS 05. The tool attempts to enable an already-created official \`CTetrisLuaAI\` object in a local Marathon game state, allowing TOP's own frame scheduler and input path to run.

The controller performs strict build and object checks before a single aligned DWORD write at the verified Marathon scheduler gate (\`object + 0x7C\`). It does not inject code, patch instructions, create remote threads, simulate input, or modify game files.

**Experimental status:** static analysis and source-level checks only. It has not been validated in a live TOP session on the user's Windows machine. Use only in authorized local/private training, never in public online play.

See [Chinese quick start](README_先看这里.md) and [reverse-engineering notes](docs/REVERSE_ENGINEERING.md).