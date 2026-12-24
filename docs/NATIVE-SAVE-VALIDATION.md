# Original saved-game validation

Local development report, 24 December 2026, after OpenCiM 1.0.5.
The fixtures are the 32 saved campaign packages in the locally installed game
and its owned Collection add-ons. This does not establish support for every
external save or modded installation.

## Imported state

| State | Verified scope |
| --- | --- |
| Private vehicles | 25,631 moving drivers, 30 parked arrivals and 16,411 parked vehicles restored in direct checks of the installed maps |
| Autonomous vehicles | 407 trains, 301 boats and 51 aircraft restored; every stored forward train reference matched |
| Citizens and passengers | Identities, homes, workplaces, ownership, schedules, car-access walks, queues, aboard passengers and transfer itineraries imported |
| Original walking routes | 33,795 walker records audited across 32 maps; 31,922 packed path blocks pass length and cursor checks, of which 31,841 have a usable current waypoint |
| Animals | Native models and poses retained; ground animals finish their decoded original walking route before local roaming |
| Continued OpenCiM saves | Remaining native waypoints are retained for citizen walks, decorative strollers and animals, along with OpenCiM animation phases and movement state |

Walking routes use the original quarter-cell waypoints and the saved repeat
cursor. They are no longer replaced by a pavement search when that data is
available. Missing paths or origins still use the existing recovery logic.
Imported walkers retain the recorded position and initial waypoint height.
Road-crossing checks still apply while they follow the original route.

## Verification

The installed-game regression cases are:

```sh
build/tests/opencim-tests --test-case='native walking stream inventory*,original walking routes and animal routes*,native animals move*,native autonomous vehicles and private drivers*,original saved campaign packages*'
```

The inventory checks every remaining planar step in all installed native maps.
The continuity test imports Berlin, Vienna and London, serializes the walks,
checks every remaining waypoint after reloading, and compares continued walking
under identical traffic inputs. Animals are also compared across continued
simulation and save/reload. The selected fixtures have no unreferenced native
human walkers with routes; stroller route continuation and serialization are
covered synthetically. Synthetic tests also cover a partially consumed repeat,
invalid lengths/cursors, extension round trips, road waiting and arrival
notification exactly once.

The three route/inventory/animal regression cases pass together with 9,986,239
assertions. The continuity fixtures cover 2,611 citizen routes and 56 animal
routes. The unit suite passes 196 cases and 204,931 assertions; the macOS
application and tests build with warnings treated as errors. The existing
native-vehicle and menu-loading regressions also passed: all 32 installed
packages reopened through the game menu, and all 51 autonomous aircraft matched
their recorded routes.

A missing installation is a skip, not a validation result. The format details
and extension versions are documented in [grid.md](formats/grid.md).

## Still open

- Future walking heights on bridges and other overlapping surfaces: only the
  current native waypoint height is retained; later heights are sampled from
  terrain. The planar native route is preserved.
- Original animal animation progress and bird flight behaviour: these are not
  decoded from the native walker records. Birds still use OpenCiM roaming;
  ground animals also return to that behaviour once their native route ends.
- Exact continuation of traffic interactions: reservations are reacquired on
  loading, so passing cars can change a walker's wait and subsequent timing.
  Equal restored walking state and equal-input movement do not establish an
  identical future for the entire traffic simulation.
- Loading OpenCiM saves back into the original executable, arbitrary external
  saves and complete mod interoperability remain unverified.
