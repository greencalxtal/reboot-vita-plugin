# reboot-vita-plugin

A taiHEN plugin for PS Vita that adds a **Restart** button to the menu shown when you
hold the power button, using the same widgets and styles as the original menu.

```
                    [  ⏻ Power Off  ]
[     Cancel     ]
                    [  ↻ Restart    ]
```

The button label follows the console language.

## Compatibility

| Console | Status |
| --- | --- |
| PS Vita PCH-1000, firmware 3.65 retail | Tested (PCH-1004) |
| Other PS Vita models on 3.65 | Untested |
| PS TV | Adds nothing: its menu is left as it is |
| Other firmware versions | Does nothing |

The plugin depends on internal addresses of `SceShell` 3.65. Before hooking, it checks
the module NID and the code; if they do not match, it does not stay loaded. It never
writes to `vs0:` or modifies any system file.

## Installation

1. Copy to `ux0:data/reboot-menu/`:
   - `reboot_menu.suprx`
   - `assets/restart-icon.png` (optional: without it, the button only shows its text)
2. Add this line under `*main` in `ur0:tai/config.txt`:
   ```
   ux0:data/reboot-menu/reboot_menu.suprx
   ```
3. Restart the console.

To uninstall, remove that line and restart. If something went wrong and you could not
get that far, Ensō lets you boot while holding L to skip plugins (not tested with this
one).

Use it at your own risk.

If the interface crashes while the icon is being set up, the file
`ux0:data/reboot-menu/icon-pending` is left behind and the plugin does not try again.
Delete it to retry.

## Building

You need [VitaSDK](https://vitasdk.org) with taiHEN, and `VITASDK` set.

```sh
cmake -S . -B build && cmake --build build
```

With `-DREBOOT_MENU_DEBUG=ON` it writes a log to `ux0:data/reboot-menu/log.txt`.

The icon is generated with `python3 tools/make_icon.py`.

## Layout

| Path | Contents |
| --- | --- |
| `src/main.c` | The plugin |
| `assets/` | Button icon |
| `tools/` | Icon generator |
| `docs/FINDINGS.md` | How SceShell's power menu works internally |
