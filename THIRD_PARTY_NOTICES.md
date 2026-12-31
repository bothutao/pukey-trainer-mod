# Third-Party Notices

This project contains the following third-party components. Their licenses apply to the
corresponding files; the project's own `LICENSE` does not replace them.

## Lua 5.5.1

- Location: `vendor/lua-5.5.1/` (compiled into `PukeyTrainerOverlay.dll`)
- License: MIT
- Copyright: Copyright (c) 1994-2026 Lua.org, PUC-Rio
- Full license copy: `licenses/Lua-5.5.1-MIT.txt`
- Upstream: https://www.lua.org/ (license: https://www.lua.org/license.html)

## Dear ImGui 1.93.1

- Location: `imgui-1.93.1/` (compiled into `PukeyTrainerOverlay.dll`)
- License: MIT
- Copyright: Copyright (c) 2014-2026 Omar Cornut
- Full license copy: `licenses/DearImGui-MIT.txt` and `imgui-1.93.1/LICENSE.txt`
- Upstream: https://github.com/ocornut/imgui
- The vendored ImGui tree includes its upstream `imstb_rectpack.h`, `imstb_textedit.h`
  and `imstb_truetype.h` files. They are part of the ImGui distribution and carry their
  respective notices in the file headers / ImGui license.

## inspect.lua 3.1.3

- Location: `scripts/lib/inspect.lua` (optional Lua module for scripts)
- License: MIT
- Copyright: Copyright (c) 2013 Enrique Garcia Cota
- Full license copy: `licenses/inspect.lua-MIT.txt`
- Upstream: https://github.com/kikito/inspect.lua

## dkjson 2.11

- Location: `scripts/lib/dkjson.lua` (optional Lua module for scripts)
- License: MIT
- Copyright (C) 2010-2026 David Heiko Kolf
- Full license text: `licenses/dkjson-MIT.txt` (also included in the file header)
- Upstream: https://dkolf.de/dkjson-lua/

## Platform libraries

The Windows build links Windows SDK / operating-system libraries (D3D11, DXGI,
D3DCompiler, DWM API, Media Foundation, GDI+, WIC, WinMM, Shell, Common Controls,
and other Win32 APIs). These are part of Windows / the compiler toolchain and are not
redistributed as source in this repository.

## ISOxo / NIGHTMODE — INHUMAN CS2 Music Kit (not included)

The music box script uses the ISOxo “INHUMAN” CS2 Music Kit. The MP3 files are in
`lua/assets/music_box/` and are included in the source repository (and GitHub's
auto-generated source archives), but not in the binary release assets. They are not
covered by the project's MIT license. Source and NIGHTMODE licensing notes:
`lua/MP3_NOTICE.md`.

Reference material under the development workspace's `reference/` and private
`notes/` directories is not included in this repository.
