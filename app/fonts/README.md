# Bundled fonts

`JetBrainsMono-Regular.ttf` and `JetBrainsMono-Bold.ttf` are JetBrains Mono, converted from the
woff2 copies in the Thunder Plus engine submodule (`thunder-plus/fonts/`) with fontTools, unchanged in
outline and metrics.

- Project: JetBrains Mono — https://www.jetbrains.com/lp/mono/
- License: SIL Open Font License 1.1 — see `OFL-JetBrainsMono.txt` in this directory.
- Why bundled: the IDM Pink & Green skin (docs/DECISIONS.md) is set in JetBrains Mono on every platform;
  system fonts cannot be relied on to include it, so the app embeds it (CMake embeds these files into the
  binary — no runtime file is needed on Windows, macOS, Linux or Android).

OFL-licensed fonts may be bundled with software of any licence; they may not be sold by themselves.
