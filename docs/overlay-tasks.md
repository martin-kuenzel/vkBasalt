# In-game overlay: design and tasks

Goal: a GUI that is drawn on top of the running game and allows to turn the
effects on and off while the game is running, all at once or one by one.

## Design

- **Overlay instead of an external window.** vkBasalt already owns the last step
  before presenting, so the GUI is drawn there. It works in fullscreen and needs
  no communication with a second process.
- **Dear ImGui** builds the widgets. Its stock Vulkan backend is not used, since a
  layer has to call the next layer through its own dispatch table. A small
  renderer based on the existing helpers replaces it.
- **Every effect from `effects` gets a bypass.** They form a fixed chain of images.
  Turning an effect off replaces it with a copy from its input to its output, so
  nothing has to be recompiled or reallocated. Only the command buffers are
  recorded again. With no effect left, the existing "no effect" path is used.
- **Settings are options of the config** that are replaced in memory. They end up in
  the pipelines as specialization constants, so only the affected effects are created
  again, or just the pipelines for ReShade shaders. Slow effects wait until the value
  has settled.
- **All other effects are extras.** `EffectCatalog` lists the built-in effects, the shaders with a path in the
  config and the files in `reshadeIncludePath`. The ones that are not in `effects` start turned off and are only
  created when they are turned on, so hundreds of shaders cost nothing. They are not part of the fixed chain of images.
  Instead, all of them share a single additional set of images: the current image is copied there, and the effect
  reads the copy and writes back to the image it came from. So an extra effect needs one more copy, but no memory for
  images of its own chain link. The copy reads from the swapchain images, which needs `TRANSFER_SRC`. Without it there
  are no extras.
- **An effect that can't be created must not harm the game.** The constructors throw an exception with a message for the
  user. A configured effect is replaced with its bypass, an extra one is turned off. The overlay shows the message.
- **Saving edits the config file** instead of writing a new one. `config_file` replaces
  only the changed values, with the parser that is also used to read the file. An
  empty `disabledEffects` list is written as `disabledEffects =`, which is ignored like
  a missing option. The global and the system-wide files are not
  changed, they are copied to a profile for the program instead, see `executable_name`.
- **Input is polled through X11**, like the existing toggle key. The mouse position
  is read relative to the window the Vulkan surface was created for. Everything is
  also usable with the keyboard, because many games capture the mouse.
- **The game's input is blocked with active grabs** of the pointer and the keyboard on
  the layer's own X connection. This stops core events and XInput2 events of the master
  devices, but not raw events and events of the slave devices. Grabbing the master
  devices with XInput2 makes no difference. Grabbing the slave devices also blocks raw
  events, but detaches them from the cursor. The grabs only start and end while no key
  is half pressed, so that nothing gets stuck in the game, and a watchdog thread releases
  them if there are no more frames.

## Branching model

`main` <- `dev` <- `task/NN-name`. Every task has its own branch that starts at
`dev` and is merged back with a merge commit once it builds and is tested. `dev`
goes to `main` through a pull request.

## Tasks

| # | Branch | Content | Done when |
| --- | --- | --- | --- |
| 1 | `task/01-plan` | this document | |
| 2 | `task/02-effect-state` | which effects are on, `disabledEffects` option | unit test passes |
| 3 | `task/03-live-toggle` | bypasses, record command buffers after a change | output matches the selected effects |
| 4 | `task/04-overlay-input` | window of a surface, mouse and focus state | no crash without X11 or window |
| 5 | `task/05-imgui` | bundle Dear ImGui | builds as a static library |
| 6 | `task/06-overlay` | renderer, GUI, `overlayKey` option | effects can be switched by mouse and keyboard |
| 7 | `task/07-docs` | README and example config | |
| 8 | `task/08-remove-all-buttons` | remove "All on"/"All off", the main switch already covers it | |
| 9 | `task/09-effect-settings` | change the options of the effects in the overlay | sliders change the image, unit test passes |
| 10 | `task/10-save-settings` | save the settings, the selection and the main switch to the config file | comments and order are kept, a restart uses the saved values, unit test passes |
| 11 | `task/11-block-input` | keep mouse and keyboard away from the game while the overlay is open, `overlayBlockInput` option | game gets no core events, Alt+Tab works, a hanging game gets the input back |
| 12 | `task/12-robust-reshade-effects` | shaders that can't be compiled, missing textures and bad LUT files don't crash the game | broken files only give an error message |
| 13 | `task/13-effect-catalog` | find all effects that exist, state for effects that are not in the config | unit test passes |
| 14 | `task/14-load-on-demand` | turn on every effect in the overlay, "More effects" section, errors in the overlay | extras can be switched and saved without editing the config |
| 15 | `task/15-docs` | reference of all options, build instructions, README | every option in the code is documented |
| 16 | `task/16-releases` | version, changelog, CI and release workflow | a tag creates a release with a tarball |
| 17 | `task/17-old-loaders` | query the surface functions in `vkCreateInstance`, later older loaders return the layer itself | no hang with loader 1.3.204 |

## Needs manual testing

These need real hardware or games and are not covered by the tasks above:

- AMD, Intel and NVIDIA drivers
- games through Proton/Wine (DXVK, vkd3d) and gamescope
- 32 bit builds
- HDR swapchains
- "More effects" with swapchain images that are compressed by the driver, since `TRANSFER_SRC` is added to their usage
- `Flair.fx`, which crashes in the code that lavapipe generates, although the validation layers report nothing
