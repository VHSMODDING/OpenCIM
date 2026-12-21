# Water surface

OpenCiM combines a simulated height field for boat disturbances with wind-driven
background waves. Both displace the surface mesh and change its shading. It
retains the original game's normal textures, colours, lighting, shallow-water
transparency and optional city reflections.

## Map editor

Select the water tool under Terrain > Decorate. Its panel offers:

- **Add / remove**: the original tool, toggling water on a sufficiently low cell.
- **River**: small background waves and moderate damping of boat disturbances.
- **Lake**: slower, smoother ripples and faster damping.
- **Sea**: longer, larger background waves and slower damping.

Choose a profile, then click existing water. The profile applies to all water
cells connected through their four sides. Disconnected bodies can have different
profiles. A continuous river opening into the sea currently shares one profile.
Clicking again with a profile selected does not drain the water.

The change is one timeline action and supports undo. OpenCiM saves the profiles
in its own grid extension, separately from the original terrain flags. Maps
without profiles default to River; there is no automatic river/sea classification.
Like the existing terrain actions, dated profile changes are applied while
loading a map or replaying the editor timeline, not during a running game's
daily growth. The original engine does not use this metadata.

## Simulation and limits

The disturbance field uses a damped wave equation with height and vertical
velocity, stepped at 30 Hz. Moving boats inject a small displacement dipole and
foam near their stern. All supplied moving boats contribute; the previous
eight-boat shader limit is removed. Disturbances persist when a boat moves away,
interfere, reflect at dry boundaries and dissipate. Depth affects propagation
speed. Narrow dry embankments are checked between simulation nodes too.

The field covers the map independently of the camera, with at most 769 nodes
on either side, and runs on the CPU. The renderer uploads height, slopes and
foam to a texture after a simulation step. The surface mesh samples that field
and two analytical wind waves; the native normal textures provide small detail.
Secondary views reuse the field. A paused game stops new hull forcing while
existing disturbances continue to decay. Reloading a city clears transient waves.

This is a visual surface simulation, not a three-dimensional fluid solver.
It does not transport water volume, change the navigation level, float the boats,
flood land, calculate river currents, or simulate breaking waves and spray.
Rain rings and wind waves remain procedural. Foam decays where emitted rather
than being advected. Large maps have coarser disturbance resolution. These limits
are intentional for this first implementation.

Synthetic tests cover persistence, propagation, damping, dry boundaries at native
and coarse resolution, frame-rate independence, more than eight boats, resetting
and editing the field, and grid/timeline serialization. Installation tests cover
profile selection in the native editor, saving and undo.
