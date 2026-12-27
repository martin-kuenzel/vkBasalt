# Changelog

The format is based on [Keep a Changelog](https://keepachangelog.com/en/1.1.0/), the versions follow
[Semantic Versioning](https://semver.org/).

This is a fork of [DadSchoorse/vkBasalt](https://github.com/DadSchoorse/vkBasalt). It starts at the
commit [`4f97f09`](https://github.com/DadSchoorse/vkBasalt/commit/4f97f09ffe91900e6ca136cc26cf7966f8f6970d)
from May 2023, which is v0.3.2.9 plus two small fixes. For older versions see the
[releases of the original project](https://github.com/DadSchoorse/vkBasalt/releases).

## 0.4.0 - Unreleased

The first version of the fork. Existing config files continue to work, but `cas` has to be in `effects` now.

### Added

- An overlay to control the effects while the game is running. It is opened with the `End` key, or the one set
  with `overlayKey`, and can be used with the mouse or the keyboard. Needs X11 or XWayland.
  - a main switch and a checkbox for every effect
  - all existing effects can be turned on without changing the config: the built-in ones, those defined with
    `name = path.fx`, and every `.fx` file in `reshadeIncludePath`. They are loaded when they are needed.
  - sliders for the options of the effects, also for the variables of ReShade shaders
  - a button to save the changes for this game only. Comments and the order of the config file are kept.
- Profiles, config files for single programs: `~/.config/vkBasalt/profiles/<executable>.conf`. The overlay creates them as a copy of the global
  config file, which isn't changed. With Wine and Proton they have the name of the `.exe`.
- `disabledEffects` option for effects that are turned off at launch.
- `overlayBlockInput` option. By default, mouse and keyboard input is kept away from the game while the overlay is
  open. Raw input and gamepads can't be blocked.
- `autoActivate` option. With `False`, vkBasalt is only active in programs that are started with `ENABLE_VKBASALT=1`.
- Desktop notifications about problems, e.g. an invalid value in the config file or an effect that doesn't work. They need `notify-send` or
  `gdbus` and can be turned off with `VKBASALT_NOTIFY=0`.
- Documentation of all options in `docs/configuration.md` and build instructions for Debian, Ubuntu and Arch Linux
  in `docs/building.md`.
- `vkbasalt-shader-check`, a program that checks which ReShade shaders work on this machine, see
  `docs/shader-check.md`.
- Release tarballs with the 64 bit and the 32 bit library that can be extracted into any prefix.
- Unit tests, `meson test` runs them. With `-Dwith_integration_tests=true` it also runs a Vulkan program with vkBasalt.

### Changed

- There are no effects by default, neither without a config file nor without the `effects` option. It was `cas` before.
- vkBasalt is active in every program that uses Vulkan, `ENABLE_VKBASALT=1` is no longer needed. `DISABLE_VKBASALT=1` turns it off
  for a program, `autoActivate = False` for all that are started without `ENABLE_VKBASALT=1`.
- Only warnings and errors are logged by default. `VKBASALT_LOG_LEVEL=info` shows the used config file and options as before.
- The file in `VKBASALT_LOG_FILE` is only created if there is something to log. If that isn't possible, the log goes to stderr.
- The version number follows Semantic Versioning and is defined in `meson.build`.

### Fixed

- Problems with vkBasalt no longer affect the program. Effects that don't work are skipped, and if nothing else is possible the original
  image is shown.
- A directory with the name of a config file is skipped instead of being used as an empty file.
- ReShade shaders that can't be compiled and missing textures no longer crash or hang the game. The overlay shows the reason.
- More ReShade shaders work, among them CAS, Deband, GloomAO, PD80_01A_RT_Correct_Contrast, PD80_01B_RT_Correct_Color, qUINT_deband,
  RadiantGI and Smart_Sharp.
- An effect always waits until the one before it is finished.
- ReShade shaders that read their last frame, e.g. PD80_01B_RT_Correct_Color, could stay black until the next start.
- No crash if `DISPLAY` is set but the X server can't be reached.
- No crash if `HOME` is not set.
- Config files with Windows line endings are read correctly.
- `.cube` files are read correctly if the game uses a language with a decimal comma. All colors were rounded down to 0 or 1.
- ReShade shaders work if the game uses the Turkish language. Names like `SV_Position` or `Point` were not recognized.
- The compiler for ReShade shaders always gives the same result for the same shader. Some constants were written more than once.
- `deband` uses `debandMaxdiff` as documented, it was more than four times too high. The picture changes slightly, a bit more
  detail is kept.
- `dlsDenoise` had no effect, and its values were calculated wrong. With the default options, the picture of `dls` changes slightly at most.
- Lines of `.cube` files that start with a negative number, `+`, `.` or white space are no longer skipped, which mixed up
  all colors behind them. Values outside of the range are limited to it.
- `DOMAIN_MIN` and `DOMAIN_MAX` of `.cube` files are the range of the input colors, as in the specification, instead of scaling the
  colors of the table. `LUT_3D_INPUT_RANGE` is supported too. Files with a table in the units of the domain, e.g. 0 to 255, work as before.
