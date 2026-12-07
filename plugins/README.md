# Plugins

Optional shared-library extensions loaded by gmloader-next at runtime. Each plugin is a standard aarch64 `libfoo.so` that the host opens with `dlopen` after `libyoyo.so` is patched. Plugins register GameMaker function bindings via the host-provided ABI in [`../gmloader/gml_plugin_api.h`](../gmloader/gml_plugin_api.h).

## Loading

Ports enable plugins via `gmloader.json`:

```json
{
    "plugins": [
        { "path": "libfmodgms2.so", "config": { "bank_dir": "fmodBanks" } },
        { "path": "libfmod-gamemaker.so" }
    ]
}
```

`path` is resolved through `LD_LIBRARY_PATH` (which the port launcher sets to include `$GAMEDIR/libs`). `config` is optional; the host serializes it and hands the JSON string to the plugin's `gml_plugin_register` entry.

## ABI

Plugins export one symbol:

```c
extern "C" int gml_plugin_register(const gml_plugin_api_t *api, const char *config_json);
```

`api` carries function pointers for `Function_Add`, `YYGetInt32/64/Real`, and `YYCreateString` resolved out of libyoyo. Return 0 on success.

`Extension_Add` replaces one of the game's extension functions. YYC games need `"disable_extensions": false` for it, and their other extension functions return 0.

`resolve_symbol` returns the address of a libyoyo symbol. `rehook` replaces a libyoyo function with `dst` and returns a handle. Both return null if the runner has no such symbol. `rehook_lift(handle, 1)` puts the original back so `dst` can call it, and `rehook_lift(handle, 0)` hooks it again.

`load_apk_file` returns a copy of a file in the game's APK and its size, or null if the APK has no such file. The plugin frees it with `free`.

## Existing plugins

- [`fmod-gamemaker/`](fmod-gamemaker) -- the `fmod-gamemaker` GML extension (snake_case flat API: `fmod_init`, `fmod_event_one_shot`, ...).
- [`fmodgms2/`](fmodgms2) -- the community `fmodgms2` extension (camelCase class-style: `studioSystem_initialize`, `eventInstance_start`, ...).
- [`dualscreen/`](dualscreen) -- a second-screen window for games that call the functions below. Config `title` sets the window title, which ROCKNIX matches to enable the display and its touchscreen.
- [`locket/`](locket) -- native code for YYC games, from the `.locket` image in the game's APK that locket builds out of the Windows exe. `make DEBUG=1` builds `build/debug/liblocket.so` with the `LIBLOCKET_*` debugging switches.

### dualscreen

| Function | |
| --- | --- |
| `DualScreen_Available()` | Returns 1 if there's a second display. |
| `DualScreen_Enable(enable)` | Opens or closes the window. Returns 1 on success. |
| `DualScreen_Ready()` | Returns 1 while the window is open. |
| `DualScreen_Width()`, `DualScreen_Height()` | Size of the second screen in pixels. |
| `DualScreen_Begin()` | Starts a frame. Returns 0 if the window isn't open. |
| `DualScreen_Draw(x, y, width, height, u, v, part_width, part_height, brightness, blend)` | Queues part of the current surface target, up to 16 per frame. `x` to `height` are screen pixels from the top left, `u` to `part_height` are fractions of the surface. Don't change the surface before `DualScreen_End`. |
| `DualScreen_End()` | Draws the frame. Returns 1 on success. |
| `DualScreen_Touch()` | Returns touches since the last call as JSON, or an empty string: `dx` and `dy` (drag), `zoom` (pinch, in powers of two), `tap`, `x` and `y` (first finger), `originX` and `originY` (where it went down). |
| `DualScreen_Swap(enable)` | Reads touches from the game's window instead of the second screen. |
| `DualScreen_SwapFrame(x, y, width, height)` | Copies part of the game's window to the second screen. `y` counts from the bottom. Reset the surface target first. |

The FMOD plugins each link their own copy of `FMOD_SDL` and the FMOD Studio API libraries.

## FMOD version compatibility

The FMOD plugins must be built against FMOD Studio API headers whose SONAME matches the libfmod / libfmodstudio used by the game. The shipped library SONAME has to match the runtime SONAME the bank files were authored against.

If you need an older FMOD generation, override `FMOD_DIR` per plugin to point at a sibling SDK extraction at that version, and ship the matching `libfmod.so.N` / `libfmodstudio.so.N`.
