# Water surface

Wind and boat pressure drive a shared shallow-water field. The mesh follows
the simulated height plus an analytical swell. Its eight travelling components
fade near banks and in shallow water. Wide reaches of untagged maps can
therefore have swell while narrow channels on the same map stay sheltered.
This uses grid distance to land and depth, without inferring tides or a sea
profile from a city name. The map edge itself does not count as land.

OpenCiM generates a seamless 256 by 256 slope texture from 320 directional
waves with different phases. Three moving layers sample its mipmaps at
different scales. The game's water-n texture adds close detail. These layers
affect the light and reflections only. The renderer blends reflected light
with a muted green body colour, shifting towards blue on open water.
A filtered sun glint rolls off at high intensity. City reflections remain
optional. Foam follows hull disturbances and shallow crests.

## Map editor

Select the water tool under Terrain > Decorate. Its panel offers:

- **Add / remove**: the original tool, toggling water on a sufficiently low cell.
- **River**: small background waves and moderate damping of boat disturbances.
- **Lake**: smoother ripples and faster damping.
- **Sea**: larger background waves and slower damping.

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

The CPU solves linear shallow-water equations at 30 Hz on a fixed wet grid
with at most 769 nodes per side. Each wet edge carries a single depth-integrated
flux. Its two cells exchange equal volumes. Dry edges reflect waves, including
thin embankments detected between coarse nodes. The shallower side limits the
wave speed, capped at 8 m/s. Moving stern pressure displaces water and leaves
foam. The solver uploads height, slopes and foam to the renderer.

When terrain changes, two grid passes measure open water to the west and north
and the shorter of the two local spans. The resulting exposure controls gust
strength, drag and ripple amplitude. A narrow
canal can therefore stay sheltered even when connected to an open harbour.
Wind direction is fixed towards positive X and Z. Weather sets its strength.
The exposure scales and wind stress are artistic parameters, without calibration
to measured conditions in individual cities.

Secondary views reuse the field. A paused game stops new hull forcing while
existing disturbances continue to decay. Reloading a city clears transient waves.

The shoreline and reference level remain fixed. There are no prescribed
river discharges, tides, locks, flooding, buoyancy or breaking waves. Wind
ripples below grid scale and rain rings remain procedural. Foam decays where
emitted. The grid is coarser on larger maps.

Synthetic tests cover closed-basin volume, shelter, wind response, persistence, propagation, damping, dry boundaries at native
and coarse resolution, frame-rate independence, more than eight boats, resetting
and editing the field, and grid/timeline serialization. Installation tests cover
profile selection in the native editor, saving and undo.
