# NA2 Evolution Online

PS2 emulator with rollback netplay for the **NA2 Evolution** mod (Narutimate Accel 2). Test version.

This repository contains only the source code of the emulator. It contains no BIOS, no disc image and no files of the mod. You need your own.

## Download

Actions tab → newest green run → **NA2EvolutionOnline** at the bottom of the page (needs a GitHub account).

## What it is based on

- [PCSX2](https://github.com/PCSX2/pcsx2) 2.8.2
- [Mawarunco](https://github.com/rmikorow/mawarunco) (commit 552b9cf), the rollback fork of PCSX2 for Fate/unlimited codes, with [GGRS](https://github.com/gschup/ggrs)
- The disc read fix comes from [PCSX2-NA228](https://github.com/solid1353/pcsx2-na228)

This is a modified version and is not supported by those projects. Please do not report its problems to them.

## Changes (December 2026)

- Picture stays correct during rollbacks in games that draw at 30 fps
- Fixed a desync at the start of a match on slow connections, and one tied to pending disc reads
- Code written for Fate/unlimited codes stays off in other games
- New start window (`pcsx2-qt/Na2Launcher.*`): host, join by IP address, play offline
- Both players' disc images are compared before a match starts

## Build

See [`.github/workflows/na2_windows.yml`](.github/workflows/na2_windows.yml). The package is put together by [`tools/na2/make-package.ps1`](tools/na2/make-package.ps1).

## License

GPL-3.0-or-later, see [COPYING.GPLv3](COPYING.GPLv3).
