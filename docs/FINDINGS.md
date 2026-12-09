# Findings

Everything below comes from a PCH-1004 (real firmware 3.65, reporting 3.72 through a
spoof, Spanish UI, Ensō/taiHEN) and its `vs0:vsh/shell/shell.self`.

## SceShell

- Binary: `vs0:vsh/shell/shell.self` (3,139,229-byte SELF according to the listing).
- Decrypted copy: `analysis/shell.elf` (ELF32 ARM, 6,731,976 bytes,
  sha256 `542a566e3f55d7bb73a9ab84e005bebb51143517db69abe6674afba8ab40e57c`).
- Load: base `0x81000000`; segment 0 (RX) `0x81000000-0x815420f4`;
  segment 1 (RW) `0x81543000-0x815d6fbc`.
- Ghidra analysis: 19,730 procedures.
- Decrypted with `vita_agent.py decrypt` (vita-agent-use); no PC-side decryption needed.

## Power plugin

- `FUN_8100102c` registers the shell plugins. For power it registers:
  - name `power_manage_plugin`
  - RCO `vs0:vsh/shell/power_manage_plugin.rco`
  - page `__main__`
  - callbacks: `0x81234950` (config: writes 0x16 and 0xa0000),
    `0x8123495c` → `FUN_81236c4c`, `0x81234964` → `FUN_81234fa8`,
    `0x8123496c` → `FUN_81235090`, `0x81234974` → `FUN_814098dc`.
- `FUN_81234fa8` allocates 0xc0 bytes and calls `FUN_81234b72` (constructor).
- `FUN_81234b72` stores the object in `DAT_815abf40` and fills a table of 27
  callbacks at `DAT_815abf64`:
  `0x812351b7, 0x8123530f, 0x812353d9, 0x812353f3, 0x8123540d, 0x81235421,
  0x81235433, 0x81235444, 0x81235456, 0x81235468, 0x812354a6, 0x812354d6,
  0x81235523, 0x8123553b, 0x81235663, 0x812356c3, 0x81235771, 0x812357e9,
  0x812357fc, 0x812358d1, 0x8123590c, 0x81235984, 0x8123598c, 0x8123599c`
  (indices 0xb and 0xc are `0x814098dd`, a bare return).
- `DAT_815abf64[0xf]` = `0x8123553b` → `FUN_8123553a`: the plugin's **start handler**
  (confirmed by a comment in psp2-tooling's retail-cp project). It talks to
  `topmenu_plugin` and decides whether to show the power menu.
- The plugin also creates `SceShellPowerManageSurfacePool` (`FUN_8145afa8` with the
  name, and `FUN_8145c698`/`FUN_8145c778`) and registers `SceShellPower`,
  `SceShellUsb` and `SceShellCtrl` (`FUN_814574b8`).

## Menu RCO (`power_manage_plugin.rco`, 48,048 bytes)

Decompiled with RcoDecompiler into `analysis/power_manage_plugin/`.

- XML: `analysis/power_manage_plugin/power_manage_plugin.xml`.
- Languages: `locale/plugin_locale_<xx>.xml` (and compressed `.rcs`).
- Strings by ID:
  - `0xFA617A89` = "Power Off"
  - `0x6186AB04` = "Standby"
  - `0xADCD9ADF` = **unknown** (not defined in this RCO)
- Pages: `0x2D42C31C`, `0xA3C0A317`, `0x892604C8`, `0xB4093C4B`.
- Templates:
  - `0xA50912E8`: **the hold-power menu on Vita**. `box` `0x22BCFCA7`
    (`layout_type=2`, spacing 40) with `button` `0xDAA3B740` (grey, label
    `0xADCD9ADF`, cancel handler) and `image_button` `0xDC1CF502` (red, Power Off).
    Buttons are 340x92.
  - `0x0EFF7771`: the same menu on PS TV: Standby `0x8BBDF6D8` + Power Off, help text
    `0x1B2D7777` and `plane_button` `0xD53C8E93`.
  - `0x26ED2778`: full-screen background of the menu (`group` `0x05C1A805`).
  - `0xF5228777`: clock, date and `list_view`: the lock screen with notifications,
    **not** the power menu (`0x1124B9A6` is its row).
  - `0x4852BD17`: battery icons.
- There is no "item list": the menu is a set of fixed buttons in the template.

## The power menu in code (static analysis, 3.65)

- SceShell NID: `0x5549BF1F` (3.65 retail).
- Trigger: the `SceShellPower` callback (`FUN_8123607e`), on bit `0x40000000` of
  `notifyArg`, calls `FUN_81236ca0(plugin + 0x94)` on Vita and powers off directly on
  PS TV. The callback UID is at `plugin + 0xAC` (`plugin` = `*0x815abf40`).
- `FUN_81236ca0` builds the dialog. Object (`*0x815abfd8`):
  `{root, poweroff, cancel, standby (PS TV only), back (PS TV only), help}`.
- Click events (`0x10000008`):
  - Power Off `0x81237dba`: `FUN_812353f2(0x81237dd5, 0)` removes the back handler
    and `FUN_8124a6e2(0, 0)` queues the power off.
  - Cancel `0x81237dd4`: `FUN_812379ee(dialog)`.
  - Standby `0x81237de6`: `FUN_81235522`.
- `FUN_81237ace` (event `0x100004` of Power Off): adjusts the icon and fades in the
  `poweroff`, `cancel` and `standby` buttons over 100 ms.
- An event handler is 16 bytes from `scePafMalloc`:
  `{vtable 0x8152e744, flags=2, userdata, function}`.

### Restart already exists, without a button

SceShell's power queue has jobs by type (dispatch at `0x8124bbf0`):

| Type | Call | Queued by |
| --- | --- | --- |
| 12 | `scePowerRequestStandby` | `FUN_8124a6e2` (Power Off button) |
| 13 | `vshPowerRequestColdReset` | `FUN_8124a7d8` |

`FUN_8124a7d8` has the same signature as the power-off one and is used by the IPC
dispatcher (`0x8124d440`, command `0xc000c`). The PS TV menu has no restart button
either.

## ScePaf widgets (`vs0:sys/external/libpaf.suprx`)

Decrypted copy in `analysis/libpaf.elf`
(sha256 `dd1c0b0b039baf1717dc6ef15e9a954bf7d0ddcb777e7c24b4611baf4de88631`).

| NID | Function |
| --- | --- |
| `0x9D304F4A` | find child by `{data, length, 0, id}` |
| `0x99300D8B` / `0xAB0DB9B0` | template parameter / open template `(plugin, parent, element, parameter)` |
| `0xFB7FE189` | register event `(widget, event, handler, 0)` |
| `0xE29AB31F` | position `(float, widget, vec4, anim, 0x10000, 0, 0, 0)` |
| `0x4588699E` | visibility animation `(float, widget, anim, 2, 0)` |
| `0xFC5CD359` / `0x1B77082E` | `scePafMalloc` / `scePafFree` |

In a widget: `+0x28` position, `+0x48` size, `+0x14C` id, `+0x196` bit 7 visible.
`+y` points up and the origin is the centre. Virtual method `+0x11C` sets the text
(taken from Quick Menu Plus).

## How the plugin works

It hooks `FUN_81236ca0` and `FUN_81237ace` without touching the RCO:

- Template `0xA50912E8` is opened a second time; its grey button becomes Restart and
  the red one is hidden. Same styles and textures. Since the copy repeats the IDs, the
  original box's ID is set to 0 while it is opened.
- The new button is stored in the `standby` slot, so SceShell fades it in and closes
  it like the others. `FUN_812379ee` zeroes the whole dialog when closing it.
- Restart does the same as Power Off, with `FUN_8124a7d8` instead of `FUN_8124a6e2`.

Replacing the RCO was ruled out: `power_manage_plugin.rco` is also the lock screen
(a mistake there affects boot), there is no proven recompiler, and it would mean
distributing a modified Sony resource.

## Positioning (verified on screen)

- The template's horizontal `layout_box` **ignores the x** given to a child button
  and vertically centres each box's group, hidden children included. Writing to the
  widget's layout hint list (`+0x1C0`) changes nothing.
- So whole boxes are moved: the original one a quarter row up, Power Off half a row
  inside it, and the copied box 380 to the right and half a row down (row = 132).

## Icon

- The system font has no circular arrows (U+21BA, U+21BB, U+27F3 and U+267B render as
  `_`), so it is a PNG.
- SceShell loads a loose PNG like this (`0x81181df4`-`0x81181e86`): string
  `{data, length}`, `loader->vtable[+0x08](loader, &path, &surface, 0, 0, 0)`,
  `widget->vtable[+0x110](widget, &surface, 0, 0)` and
  `surface->vtable[+0x1C](surface)`.
- The loader used hangs from `*(seg1 + 0x123B0)` (there is another at `0x8156686c`,
  tied to a plugin's lifetime). After changing the PNG without renaming it, the old
  one kept showing until a restart.
- To host it, template `0x4852BD17` (battery) is opened inside the button and its
  first 120x60 plane (`0xEBB268FE`) is used; the others are hidden. The image goes on
  that plane, not on its 36x36 child, otherwise the parent's background shows as a
  rectangle. That is why the PNG is 120x60.
- The button text is centred and its widget was not located: to make room for the
  icon, leading spaces are added (a space is about 10.4 px). The text width in each
  language is an estimate; it has only been seen in Spanish.
- Before setting it up, `icon-pending` is created and then deleted, so that an attempt
  that crashed SceShell is not repeated.

## Test status (PCH-1004, 3.65)

Seen on the console: loading, placement of the three buttons, the Spanish label, the
icon, and pressing Restart, whose reset request returned 0.

The original Vita menu does not close with the back button (circle): checked with the
plugin disabled. The plugin does not noticeably delay the menu either.

Not confirmed: d-pad focus, Cancel, opening the menu several times, Power Off with the
plugin loaded, other languages, PS TV and recovery with L.

## Tools

- `reference/RcoDecompiler` (Princess-of-Sleeping): built at
  `reference/RcoDecompiler/build/RcoDecompiler`. Usage:
  `./RcoDecompiler file.rco` → folder with the XML, textures and locales.
- `reference/QuickMenuPlus` (GrayJack's fork of cuevavirus's plugin): reference for
  injecting UI into the quick menu with ScePaf.
- VitaSDK already ships `psp2/paf.h`, `psp2/paf/*` and `libScePaf_stub.a`.
- Console access: `vita-agent-use`.
