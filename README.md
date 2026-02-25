# statusman

Native C++ replacement for Claude Code's PowerShell statusline. Reads JSON from stdin, fetches Anthropic usage API, outputs ANSI-colored status to stdout.

## Requirements

- Windows 10/11
- [Visual Studio 2022 Build Tools](https://visualstudio.microsoft.com/downloads/#build-tools-for-visual-studio-2022) with **Desktop development with C++** workload
- [CMake](https://cmake.org/download/) 3.25+

## Build

```bat
build.bat
```

Output: `dist\statusman.exe` (statically linked, no runtime deps)

## Usage

statusman reads the Claude Code status JSON from stdin and writes an ANSI-colored status line to stdout.

Configure it in `~/.claude/settings.json`:

```json
{
  "statusCommand": "statusman.exe"
}
```

Or pipe JSON manually:

```bat
echo {"model":{"display_name":"Claude Sonnet 4.6"},"context_window":{"context_window_size":200000,"current_usage":{"input_tokens":5000}}} | statusman.exe
```

## Output

Three lines:

```
Claude Sonnet 4.6 | 5k / 200k | 2% used 5,000 | 97% remain 195,000
current: ●●○○○○○○○○ 20%    | weekly: ●●●●○○○○○○ 40%
resets 3:30pm               | resets feb 28, 9:00am
```

Colors:
- Green → below 50% used
- Orange → 50–70%
- Yellow → 70–90%
- Red → 90%+

## How it works

1. Reads Claude Code's status JSON from stdin
2. Checks `%TEMP%\statusman-usage-cache.json` (60s TTL)
3. On cache miss: fetches `api.anthropic.com/api/oauth/usage` using the token from `~\.claude\.credentials.json`
4. Formats and writes ANSI output to stdout
