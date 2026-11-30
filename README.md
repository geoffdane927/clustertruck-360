# Clustertruck 360

A native Xbox 360 first-person endless truck-jumping prototype written in C++ with the Xbox 360 XDK Direct3D 9 APIs.

## Current prototype

- First-person camera and Xbox 360 controller movement/look.
- Jumping with A (or right trigger), with gravity and air control.
- Procedurally spawned trucks with independently phased side-to-side and forward/back motion.
- Truck rendering range is 105 world units; trucks are removed after falling 145 units behind the player.
- Projectiles spawn ahead and travel toward the player's position.
- Falling or being hit ends the run. Start or A/right trigger restarts.
- The run distance is tracked internally as the player's forward world position.

## Controls

| Input | Action |
|---|---|
| Left stick | Move |
| Right stick | Look |
| A / right trigger | Jump; restart after a crash |
| D-pad | Move in cardinal directions |
| Start | Restart after a crash |

## Build

Open the repository in an Xbox 360 XDK / Visual Studio 2010 native Xbox 360 project and add `src/xdk_main.cpp` to the project. The source uses `xtl.h`, `d3d9.h`, `d3dx9.h`, and `xinput.h`, and links against `d3d9.lib`, `d3dx9.lib`, and `xinput.lib`.

This repository currently contains the game source, not a generated Visual Studio solution or a packaged `default.xex`. The source has not yet been compiled against an installed Xbox 360 XDK, so SDK-version-specific compile or link adjustments may still be needed.
