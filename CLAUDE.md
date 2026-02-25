# statusman

Native C++ replacement for Claude Code's PowerShell statusline. Reads JSON from stdin, fetches Anthropic usage API, outputs ANSI-colored status to stdout.

## Build
```
build.bat
```

## Architecture
Single-file `src/main.cpp`. Plain C structs, no classes. Sequential: stdin → cache check → API fetch → format → stdout.
