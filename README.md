# Clustertruck 360

A native Xbox 360 first-person endless truck-jumping prototype written in C++ with the Xbox 360 XDK Direct3D 9 APIs.

## Current prototype

- First-person camera and Xbox 360 controller movement/look.
- Jumping with A (or right trigger), with gravity and air control. Ground and air movement acceleration and speed limits are doubled from the previous version.
- A taller first-person camera height and a larger landing collision radius to better represent a human-sized character beside full-size trucks.
- The starting player is aligned and grounded on the first trailer immediately, with the road curve normalized to start at the same position.
- Procedurally spawned rows containing at least two trucks (usually two or three) side-by-side, with wider lanes and longer gaps between rows.
- Dynamic traffic replenishment: if a clear stretch between the player and forward traffic, or between forward-moving truck rows, exceeds 1.5 truck lengths, a new row is inserted near the middle of that gap. A replacement row is only added when at least two lanes have 1.5 truck widths of horizontal clearance from existing trucks; crashed trucks still occupy space. Trucks rolling backward do not count as forward traffic when measuring the longitudinal gap.
- Full semi-truck models: long enclosed trailers, multi-axle wheels, and a separate tractor cab with windshield and side windows. The flat trailer roof is the jump/landing surface, with the player standing at a human-scale height above the road.
- The player is carried along by the moving truck while standing on it, including its sideways and forward/back movement.
- Trucks can collide when their movement brings them together. Sideways collisions have a 25% chance per collision event to cause exactly one truck to suffer an engine failure; otherwise they can leave trucks temporarily stalled. Impacts push trucks apart and reverse their sideways motion.
- When a rollback truck hits the front of a normal truck, there is a 50% chance the struck truck suffers an engine failure and starts rolling backward at 2 units/s. If the struck truck survives, the original crashed truck itself rebounds forward at 2 units/s. It returns to forward-moving traffic and can hit trucks ahead of it in further head-on collisions.
- Endless winding terrain is generated ahead of and behind the player. The truck route follows broad left/right bends, and the player is shifted sideways with the road as it turns.
- A visible sun and per-triangle pseudo-shading: each polygon is brightened or darkened according to how directly its face points toward the sun, with ambient light to keep shadow-facing surfaces visible.
- Vertical camera look is inverted (mirrored) relative to the previous control direction.
- Truck rendering range is 105 world units; trucks are removed after falling 145 units behind the player.
- Projectiles spawn ahead and travel toward the player's position.
- Main menu with controller start prompt and control instructions.
- Live distance score during a run, plus a game-over screen showing the run score and best distance for the current session.
- Falling or being hit ends the run. Press A or Start to return to the main menu.

## Controls

| Input | Action |
|---|---|
| Left stick | Move |
| Right stick | Look |
| A / right trigger | Start from menu; jump during a run |
| D-pad | Move in cardinal directions |
| Start | Start from menu; return to menu after a crash |

## Build with Visual Studio 2010

1. Install the full Xbox 360 XDK, including its Visual Studio 2010 Xbox 360 platform integration.
2. Open `clustertruck-360.sln` in Visual Studio 2010.
3. Select **Release** and **Xbox 360** in the configuration selectors.
4. Choose **Build > Build Solution**.

The solution includes `clustertruck-360.vcxproj`, configured for the XDK's `Xbox 360` platform and `2010-01` toolset. Both Debug and Release configurations are included. The game source is already included at `src/xdk_main.cpp`; you do not need to add it manually.

The project expects the XDK's Xbox 360 MSBuild platform files and libraries to be installed. A normal desktop-only Visual Studio 2010 installation does not provide them. In particular, if **Xbox 360** is missing from the project platform selector, the XDK's VS integration is not installed correctly; installing VS2010 alone is not enough.

The intended XEX output is placed under `build\\Release\\` (or `build\\Debug\\`). This project has not yet been compiled against your installed XDK, so I cannot claim that the first build is already verified; any SDK-specific compiler or linker errors will need to be fixed from the actual build output.


### Forward-scrolling world and curved terrain alignment
- Rendering uses a player-relative coordinate frame: the player stays at render-space Z=0 while terrain, trucks, and projectiles scroll toward negative render Z as the player advances.
- Simulation positions and collision checks remain in world coordinates, avoiding changes to movement, truck carrying, projectile targeting, or endless spawning.
- Terrain sections are rotated to the local tangent of the road centerline. Their forward axes follow each bend and smoothly return toward straight ahead as the curve straightens.
- Ground and asphalt use the same per-section heading and overlapping segment spacing to avoid visible seams during turns.


### Stronger winding road and road-aligned driving
- Increased the route's sweeping left/right bends and added a tighter secondary curve so the turns are visible from the driver's perspective.
- The camera and forward steering follow the road's local heading, keeping the trucks pointed along the route instead of making them appear to slide sideways across a world-straight road.
- Terrain sections are placed along the curved centerline, overlap to hide joins, and rotate relative to the player's current road heading.
- Truck trailers, cabs, and wheels rotate to follow the road; truck and player simulation/collision positions remain in world space.


### Green-horizon skybox and spherical sun
- Added a camera-centered spherical skybox with a blue upper hemisphere and a green lower hemisphere.
- The lower sky color is matched to the grass's lit top-face color so the ground blends into the horizon and gives the impression of an endless green landscape.
- Replaced the old sun cube with a tessellated sphere positioned as part of the distant sky scenery; it is not a collidable or simulated world object.


### Engine-failure rollback after truck crashes
- Each truck involved in a collision independently has a 50% chance of an engine failure.
- An engine-failed truck stops its normal movement and gradually accelerates backward to a 5-unit-per-second roll speed, creating the appearance of a dead engine and a truck coasting backward.
- Rolling trucks remain active in the truck collision system and can hit other trucks.


### Faster rollback and chain-reaction engine failures
- Engine-failed trucks now accelerate backward at 3× the previous rate (3.45 units/s²), while retaining the 5-unit/s maximum roll speed.
- When a rolling-back truck collides with the front of a normal truck, the normal truck has a 50% chance to suffer an engine failure.
- On that chain collision, the incoming/first rollback truck is slowed to 1 unit/s and the newly failed truck starts at 2 units/s before accelerating toward the normal rollback speed.
