# Campaign objective validation

Local report dated 23 December 2026, following the additions after OpenCiM 1.0.5.

The general test across all twelve scenarios passes 1,036 assertions, including
51 instances of route objectives. It reported 57 objective IDs left unfulfilled
in that specific test. Eight were already covered by the separate Berlin test;
the targeted tests now complete all 49 remaining objective IDs, including the
last 16 previously listed as open.

## Newly completed objectives

| Verification | Objective IDs |
| --- | --- |
| Metro stations and operating trains | `s01_task08`, `s03_task01`, `s05_task01`, `s05_task02`, `s12_task03`, `s12_task14` |
| Service coverage, bus fleets and interchanges | `s02_task11`, `s04_task03`, `s05_task03`, `s05_task04`, `s12_task16` |
| Specific stop removal, fleet renewal and upgraded tram shelters | `s04_task09`, `s10_task09`, `s03_task04` |
| Tram, boat and helicopter services | `s03_task07`, `s05_task05`, `s05_task12`, `s08_task12`, `s08_task14`, `s08_task15` |
| Targeted tram service and fares | `s02_task02`, `s10_task05` |
| Reputation through the original wage policy | `s01_task12` |
| Total passenger arrivals, fleet condition and advertising | `s02_task14`, `s04_task07`, `s07_task07`, `s10_task17` |
| Consecutive monthly operating profits | `s09_task01`, `s12_task01` |
| Monthly service coverage, including new tram stops | `s04_task01`, `s07_task01`, `s08_task09`, `s10_task15` |
| Continuous legal tram routes and actual tram passengers | `s01_task03`, `s02_task07`, `s12_task05` |
| Actual boat and helicopter passenger arrivals | `s02_task04`, `s12_task07` |
| Operating boat-to-bus interchanges | `s02_task05` |
| Actual passenger arrivals at destinations | `s02_task15`, `s05_task06`, `s05_task07`, `s05_task11`, `s07_task05`, `s07_task10`, `s08_task10`, `s09_task06`, `s09_task07`, `s09_task10` |

The Vienna shelter counter defect is fixed: `countStops` recognizes both the
translated name supplied by the scenario and the internal model name, and
respects the transport mask in both cases.

Construction costs are charged through `spendMoney`, using the script economy's
prices. Vehicles are bought through the original panel, and loans follow the
available banks' limits. New service tests check that lines are active and at
least one vehicle is moving. Arrival tests require the original passenger
counts. Destinations are served from workers' homes and citizens' observed
journeys. The tests do not assign arrival counts or completion states: these
come from the original events and conditions.

The final sixteen validations use `tests/test_campaign.cpp`. Coverage is measured
from actual monthly journey statistics; operating profit includes ticket income
and the original expenses, with Vienna requiring three consecutive qualifying
months. Boat and helicopter objectives count actual arrivals using their mode.
Tram construction searches legal rail plans and checks the whole route before
building, including connectivity across bridges. Construction refusals and all
original objective thresholds remain enforced.

## Reproduce the final sixteen checks

With the original game installed and the tests built:

```sh
build/tests/opencim-tests --test-case='global passenger campaign goals*,monthly operating profit campaign goals*,campaign coverage goals*,remaining tram campaign objectives*,boat and helicopter campaign goals*,Amsterdam boat interchanges*'
```

The combined run passed all six cases and 4,792 assertions; its result was
confirmed on 24 December 2026. A missing installation produces a skip, which
does not count as validation.

## Remaining campaign validation

None of the 49 objective IDs in the initial targeted list remains open.

The targeted tests offer objectives in isolation and may advance the calendar
to their normal offer dates. They do not constitute a complete campaign played
in order. This list is not exhaustive: some tasks wait for their predecessors
and may offer objectives after the initial snapshot of 173 objectives. Failure
conditions, rewards and save resumption also need testing in their actual
contexts. Closing this list therefore does not establish complete campaign
validation.

## Realistic economy checks for 1.0.7

On 25 December 2026 the targeted tests completed both consecutive-profit
objectives, `s09_task01` and `s12_task01`, with realistic economy, capacities,
city and wear enabled, all doors in use and service vehicles active. Realistic
time was selected, but scenario deadlines still use the campaign calendar.
Each scenario was loaded independently. The tests used the original objective
thresholds and the same fleet, borrowing and pricing actions as the standard
profit tests.

```sh
build/tests/opencim-tests --test-case='realistic economy campaign profit goals*'
```
