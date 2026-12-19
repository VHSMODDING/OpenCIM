# Simulation performance

Local measurement on 19 December 2026: Apple M1 Pro, 8 CPU cores, 32 GiB RAM.
The optimizations use standard C++20 threads and containers, shared by the
macOS, Windows and Linux builds. These measurements validate macOS only.

## London, realistic city, speed ×10

Command (20 seconds of displayed time, simulated at 60 frames per second):

```sh
build/opencim-cli frames addons/london/maps/london.grid 20 realistic x10
```

| Interval | Before, mean simulation time/frame | After |
| --- | ---: | ---: |
| First 10 seconds | 28.12 ms | 17.77 ms |
| Next 10 seconds | 42.44 ms | 27.65 ms |

This is approximately 35% less simulation time in this scenario. The command
excludes graphics and the scripted interface; it does not measure game FPS.
It uses the same city and population settings, rather than reducing citizens
or changing the simulation time step. Better route estimates can select
different routes, so the resulting traffic positions and counts differ.

## Changes

- Reuse the route-search heap and cache costs within each search.
- Precompute directed landmark distances to guide searches around rivers and
  one-way streets. Preparation uses up to four CPU threads on large networks,
  limited by reported hardware concurrency; small networks use one. Rebuild
  these distances after connectivity changes. Congestion remains a live cost.
- Index vehicle front positions in spatial buckets. Departure clearance and
  pedestrian crossing checks inspect neighboring buckets with the same
  distance and direction rules, instead of scanning every car.
- Keep pedestrian workers alive only while their graph and pending jobs exist.

Pedestrian route searches also use the existing worker pool (up to six worker
threads plus the calling thread). Much of the stateful traffic simulation
still executes sequentially. More available RAM does not speed up that work
by itself; the route caches use memory to avoid repeated computation.

Regression checks compare routes with an independent shortest-path scan,
exercise congestion and topology changes, and compare spatial queries with
the former exhaustive vehicle scan. Performance on other CPUs and GPUs needs
measurement on those machines.
