# OpenCiM 1.0.0

OpenCiM 1.0.0 is a local engine build. The engine reads the data files from
your installation of Cities in Motion (2011). Keep backup copies of saved games.
Accident saves created by recent versions cannot be loaded by 0.9.2 or earlier.

## Changes

- Trams wait for a clear crossover at busy termini. The Berlin stress test
  checks 24 trams on 12 lines without lowering distance or collision thresholds.
- Boats account for occupied waterways, check hull clearance, and let a ship
  at the map edge finish its turn before the next vessel enters the crossing.
- The city rechecks nearby obstacles after a terrain change moves an optional
  object such as a tree.
- [Content API v1](MODDING.md) covers paths, file precedence, patches and
  script discovery. Internal C++ interfaces and script functions may change.

## Compatibility and distribution

The [compatibility matrix](../COMPATIBILITY.md) describes the known gaps.
Testing covers the installed campaign files. Some objectives, failure and
reward paths, third-party saves, lighting variants and scripts still need
verification. Building sounds triggered by individual events are still open.

Helicopter rotors animate around the axes configured on each model. Captures
confirmed motion on two rotor layouts. Day and night captures also covered a
sedan and a steam locomotive. The Berlin test found 14 spatial building sources
and decoded four distinct recordings. Script audio reports playback time and
continues looping across exact buffer boundaries. River, lake and sea profile
changes now apply during simulation and persist in the next map save.

Local macOS packages use ad hoc signatures without notarization. Intel tests
run under Rosetta. The Windows build is cross-compiled. Windows, Linux,
Steam Deck and native Intel Mac testing on physical machines remains open.
The online release workflow is separate from local packaging.

## Local validation on 22 December 2026

The Apple Silicon build passed 184 unit tests (204,708 assertions) and
127 installation tests (2,341,426 assertions) in 1,352 seconds with
`OPENCIM_REQUIRE_INSTALLATION=ON`. The two suites ran separately and
reported no missing game files. All 184 unit tests also passed on Intel
under Rosetta. Both macOS builds used `OPENCIM_WERROR=ON`.

The menu loaded 32 campaign packages. Direct import restored 25,631
drivers, 30 parked arrivals, 16,411 parked vehicles, 407 trains, 301 boats
and 51 aircraft. All 407 trains matched every saved forward segment.
The Windows x64 build completed with warnings and has not been run on Windows.

The campaign suite started 194 tasks and checked 173 objectives. It completed
45 route objectives with new lines. Two isolated script objectives verified
the failed and completed states and the associated cash balance. The native
save tests compared passengers, transfers and waiting times after a second
save on two campaign maps.
