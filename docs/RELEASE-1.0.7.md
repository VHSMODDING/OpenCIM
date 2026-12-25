# OpenCiM 1.0.7

## Player changes

Enable **Realistic economy** in **Settings > General** before loading a city.
It is off by default. The monthly result includes the fares and fines earned
during that period. Larger vehicles with realistic capacities cost up to 25%
more in maintenance and energy. Realistic cities retain part of the traffic
reduction for large populations. With realistic wear, vehicles age by
financial month. See the [economy rules](formats/economy.md) for details.

Both economy modes retain unlimited funds after repairs and monthly charges.
New saves preserve progress through the financial year when realistic time is
active. Older saves have no record of that progress and start a new accounting
period. Keep a backup before saving an older game in this version.

Passengers at stops now use their original idle animations. Wide tram
junctions can link outer tracks to a grass median. Station window corners
are smoother while narrow frames retain their shape.

## Test scope

The [campaign checks](CAMPAIGN-VALIDATION.md) include the consecutive-profit
objectives in Vienna and Berlin with the simulation options enabled. These
checks load each scenario independently. Full campaign progression and
third-party save compatibility remain open.
