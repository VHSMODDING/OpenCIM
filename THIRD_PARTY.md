# Third-party software

The repository contains none of this code. CMake downloads it, or uses the system's copy where noted.

| Project | Version | Licence | Used for |
|---|---|---|---|
| [SDL](https://github.com/libsdl-org/SDL) | 3.4.22, or system 3.2+ | zlib | Window, input, dialogs |
| [Dear ImGui](https://github.com/ocornut/imgui) | 1.93.1, docking branch | MIT | Interface |
| [miniaudio](https://github.com/mackron/miniaudio) | 0.11.26 | Public domain or MIT-0 | Decoding of MP3 and WAV |
| [zlib](https://github.com/madler/zlib) | system, or 1.3.2 | zlib | Decompression |
| [doctest](https://github.com/doctest/doctest) | 2.5.3 | MIT | Tests only |

All of these licences are compatible with the GPL version 3. Binary packages include the licence texts of SDL,
Dear ImGui, miniaudio and zlib in `third-party-licenses/`.

The text of [LICENSE](LICENSE) comes from gnu.org. No file or code of the original game is included. The only artwork from it is its icon, in
`src/app/assets` (`opencim.ico` from `Cities In Motion.exe`, `opencim.icns` from its Steam shortcut).

The CiMx Birthday DLC community content in `content/metro-mainline`,
`content/terminalcovers`, `content/buildmod`, `content/cimcity` and
`content/hovercabs version 2` is by SpannerMonkey. Its author has authorized
its public inclusion in OpenCiM. Some original files retain their historical
personal-use notices; those notices are preserved with the source material.
