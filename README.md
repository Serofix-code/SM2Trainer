# SM2 Trainer (beta)

A trainer and dev test menu for Marvel's Spider-Man 2 on PC. Single player only. Made for the Steam version.

It's a beta, so stuff can break or crash your game. Back up your saves first. They're in `Documents\Marvel's Spider-Man 2`.

## Install

1. Download the zip from the Releases page.
2. Put `version.dll` in the game folder, next to `Spider-Man2.exe`.
3. Start the game and load your save.

To remove it, delete `version.dll`.

If you don't want it to start with the game, keep `SM2Trainer.exe` and `SM2Trainer.dll` together in any folder and run the exe while the game is open.

Your antivirus might complain, because a trainer has to load itself into the game.

## Controls

| | Keyboard | Controller |
|---|---|---|
| Open or close | F1 or Insert | Hold R3 |
| Move | Arrow keys | D-pad |
| Pick | Enter | Cross / A |
| Back | Backspace | Circle / B |
| Turn the trainer off | Ctrl + Del | |

## What's in it

* Godmode, infinite webs, one hit kills
* Powers, focus, gadgets and stealth without waiting
* Game speed, freeze and hiding the HUD
* Fly, noclip, freecam, teleport to waypoint or objective
* Unlock suits one by one or all, and remove them again
* Tech parts, tokens, skill points and XP
* Play as other characters, Venom rampage, model changer
* World states and time of day
* Spawn people (new and not much tested yet)

Things you unlock or add are saved with your game.

## Build

You need Visual Studio 2022 Build Tools with C++. Run `build.bat`.

It uses [MinHook](https://github.com/TsudaKageyu/minhook) and [bcdec](https://github.com/iOrange/bcdec). Their licenses are in `third_party`.

## License

The source code is public. See LICENSE for what you can do with it.

Not made by or connected to Insomniac, Sony or Marvel. No game files are included.
