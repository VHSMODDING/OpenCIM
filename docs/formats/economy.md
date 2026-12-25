# Economy

How the transport company earns and spends money. Read in `metro/scripts/gamedata.script`, `economy.script`,
`player.script`, `game.script`, `metro/ui/linepanel/linepanel.script`, `metro/ui/vehiclepanel/vehiclepanel.script` and
`metro/ui/hoverinfo/hoverinfo.script`, and checked against the companies saved with the campaign maps.

## Amounts

All amounts are integers in cents: the texts show them with the pattern `%it,d.20`, two decimals, and scenarios write
`$money = 40000*100` for 40,000.00. `$money = 2000000000` means unlimited money: spending does not lower it.

In the original scripts, repairs and monthly costs could lower this balance. OpenCiM keeps the ceiling intact
for those debits, in both economy modes. The ledger still records costs and outstanding loans still amortize.
A lower balance in an old save is treated as ordinary cash.

A campaign map `<folder>/map.grid` has its company next to it: `level.scenario` holds `$money` and `$currentDate`,
`gamedata.script` holds everything else, in the same variables as `metro/scripts/gamedata.script`, which gives the
starting values.

## Calendar

Dates are days, day 719528 being 1 January 1970. At normal speed the game sets `mainClock.speed = 10000`: the clock runs
10,000 times faster than real time, so a day lasts 8.64 s and a month about 4.4 min. Speeds 4x and 10x multiply this.

Check (*verified* on scenario 1): the five buses of the saved company drove 1,374 to 2,196 units in 48 to 68 days. With
a day of 8.64 s and units in metres, that is 12 to 16 km/h on average, stops included.

The original's time of day therefore turns round every 8.64 s; its light never changes. OpenCiM keeps a slower clock
for its own day and night cycle. With realistic time, the player save stores the position in the financial year
as integer milliseconds in `opencimAccountingPhase`. This preserves the next monthly and annual closing dates
across a reload. Saves without this field start at the beginning of a financial period.

## Economy cycle

`$economyHistory` gets one value a month: a random walk towards `$economyTarget`, which moves when it is reached. When a
game starts with fewer than 60 values, `level.script` runs 60 months at once. Then:

| Value | Formula, `h1` the latest value, `h4` the fourth latest |
|---|---|
| Fuel price | `int(120 * (1 + h1 * random(0.03, 0.08)))` |
| Electricity price | `int(70 * (1 + h1 * random(0.02, 0.04)))` |
| Any catalogue price | `price * (1 + h1 * 0.05)`, rounded down to 10, 50, 500, 5000 or 50000 by size |
| Fair wage | `wage * (1 + h4 * 0.05)` |

## Purchases

| Item | Price |
|---|---|
| Vehicle | `$price` of its script, through the catalogue formula |
| Sold vehicle | `price * condition * 0.9`, idem |
| Bus stop with sign, shelter, luxury | 50.00, 100.00, 300.00 (`$price` of `stops/bus0N_*.script`), from 1920, 1931, 1981 |
| Pulling down a stop | `$demolishCost` of the campaign, -50 %: half the price comes back |

## Tickets

Each passenger who gets on pays `$ticketPrices[type]`: 3.80 for a bus, 4.20 tram, 5.20 metro, 6.50 boat, 12.50
helicopter by default. Some try without a ticket, with probability `(1.2 - h7 * 0.1) * p`, where `p` by kind of citizen is
0.10, 0.05, 0.01, 0.20, 0.10, 0.05, 0.25 (blue collar to unemployed). An inspector catches them with probability
`inspectorMood / 10`, and they pay 15 tickets as a fine.

## Loans

Read in `metro/ui/hqpanel/banks.script`, `hqpanel.script`, `economy.script` and `player.script`. No saved company has a
loan, so the formulas are checked by hand only.

- Banks come from the location: `$availableBanks = [["bauern", image, margin, months, level], ...]` in
  `location.script`. A new game offers those whose level is at most the campaign's `$bankLevel` (2, 3 or 4 for hard,
  normal and easy; 3 in `game.campaign` of the scenarios). A saved company keeps its own list in `gamedata.script`.
- Rate: `int(margin * (1 + h1 * 0.1) * 4 * m) * 0.25` percent a year, `m` being 1.3, 1.0 or 0.5 for bank levels up to 2,
  3, and 4 and more.
- Amount: a multiple of 250.00, at most 80 of them, and at most the company value minus what the company already owes
  that bank. 14 loans at most. The money comes in with the month's sales.
- Company value: `money + baseCompanyValue + sum(vehicle price * condition) - debts`, never below 0, with catalogue
  prices before inflation. Vehicles in the depot count.
- Monthly payment: an annuity, `int(g * r / (g - 1) * amount)` with `r = rate / 1200` and `g = (1 + r)^months`. It is
  paid with the other running costs. The interest of the month, `int(amount * r)`, comes first; the rest lowers the
  amount. The loan ends with its last month.
- Paying a loan back at once costs what is left of it, as a purchase.

## Breakdowns

`onBroken` in `linepanel.script`: the repair costs `getPrice(int(price * condition * 0.1))`, taken from the money even if
it is not there, and counted with the purchases. The vehicle stays still `120 - technicianMood * 100` seconds.

When a vehicle breaks down is decided by the engine (`FUN_101152a0` in `GSystem.dll`, see `grid.md`): each second of
driving, below a condition of 0.99999, with the chance `0.001 * (1 - condition) / condition`; the breakdown happens at the
next stop. Neither the reliability nor the maintenance level enters it, only the condition.

## Depot

`vehiclepanel.script` and `linevehicles.script`: the depot holds the vehicles that the company owns and no line uses,
6 places for each kind of transport. They have no upkeep, no energy, no wages and no wear: the month only counts
vehicles on lines. A vehicle taken off a line goes there, its takings of the month lost. Deleting a line sends all its
vehicles there, even past the 6 places. None of the saved companies has a vehicle in its depot.

## End of the month

| Cost | Formula |
|---|---|
| Vehicle upkeep | `maintenanceLevel[type] * price * 0.0005` per vehicle on a line: 2.5 % of the price at the default 50 |
| Energy | `int(fuelConsumption) * fuelPrice + int(electricityConsumption) * electricityPrice` per vehicle |
| Loans | The monthly payment of each loan |
| Wages | `n * driver + (n+4)/5 * inspector + (n+2)/3 * technician + (n+3)/4 * office`, integer divisions, `n` vehicles on lines, a metro train counting twice. Defaults 16.00, 17.00, 17.00, 19.00 |
| Stop upkeep | `maintenanceLevel2[type] * $maintenanceCost * 0.01` per stop or station: 4.00, 7.50, 12.50 for the three bus stops |

Purchases are paid at once; running costs on the last day. Then the economy moves and the staff's mood becomes
`clamp(0.5 + (wage - fairWage) * (i + 2) * 0.00025, 0, 1)` with fair wages 11.00, 12.00, 11.00, 16.00.

Vehicles wear: `condition = condition * 0.8 + 0.2 / (1 + distance / (200000 * (0.1 + reliability * 0.9) * (0.1 + care * 0.009)))`,
with the whole distance driven in metres. The unit is confirmed by the saved games: with metres, the formula gives the
condition of the 26 vehicles of scenario 9 within about 0.01, for 1.3 to 2 km driven a month.

The condition therefore only goes down, and the maintenance level only stretches the distance (1.8 times at 100 against
the default 50, for 60 % of the vehicle's price a year). For a bus of reliability 0.5 at 1.5 km a month and about 160 s
of driving, this gives 2.7 breakdowns a year at 5 years, 5.5 at 10 and 11 at 20 at the default level, and 1.5, 3.0 and
6.2 at 100.

### Realistic wear (OpenCiM option)

Not the original's rule: the "Realistic wear" option of the General menu, off by default. The scripts' month end asks the
vehicle for its condition (`opencimWear`, see `Company::realisticWear`), and the line panels give it the maintenance level
of its kind (`opencimUpkeep`).

- Wear: the same curve, from the wear left in the vehicle rather than the whole distance. Each month the maintenance
  repairs `0.0012 * level / (1 + age / 15)` of it (6 % at 50 and 12 % at 100 when new, half at 15 years), then the month's
  distance is added. Without maintenance this is the original's rule. A saved vehicle's wear is taken from its condition.
- Breakdowns: `0.001 * (1 - condition) / max(condition, 0.35) * (1.5 - level / 100)` a second of driving.
- Same bus: 0.9 breakdowns a year at 5 years, 1.2 at 10 and 1.7 at 20 at the default level; about 0.2 at 100; 3 to 5 at
  25; as the original at 0.

### Realistic economy (OpenCiM option)

Enable *Settings > General > Realistic economy* before loading a city. The option defaults to off. It retains the starting money, interest rates, rewards, subsidies and private car settings for each difficulty.

- At month end the player script closes ticket and fine counters before computing profit, and calculates energy before recording each vehicle’s annual result. Opening the budget does not advance the month.
- With realistic capacities, compare each complete vehicle with its original capacity including trailers. Each additional multiple of the original capacity adds 5% to energy and upkeep, capped at 25%. The surcharge is rounded down to a basis point, then to whole cents per cost. Smaller vehicles get no discount. Purchase prices, wages and stop upkeep stay unchanged.
- With realistic city, the share of car owners allowed to drive is halfway between the original population-adjusted share and the full difficulty setting. A town below 18,000 keeps the full setting.
- With realistic wear, the fleet ages one month per accounting period, including in the depot. The first close estimates age from the purchase date with a minimum of one month. The saved vehicle map keeps this counter. The sandbox calendar and the length of accounting periods stay unchanged.

### Check against the saved companies

`opencim-cli economy` computes the running costs of each saved company from what it owned when its month was closed, and
compares them with `$wageExpenses`, `$vMaintenanceExpenses`, `$energyExpenses` and `$sMaintenanceExpenses`.

- 14 of the 18 campaign maps have accounts with costs (scenarios 2, 4, 9 and USA 1 have none yet).
- Wages, vehicle upkeep and energy: equal to the cent in all 14.
- Stop upkeep: equal in 11. In scenario 1 and the USA maps 2 and 3, stops were built or pulled down after the month was
  closed, which the saved map shows and the accounts do not.
- Energy is computed with the prices before the month's change, or with those of the save date: the game also redoes
  the accounts when its headquarters panel opens.
- Vehicles bought after the close (their purchase date is in the current month) are left out.

## Not used yet

- Advertising, the sale of company value, subsidies.
- How the ticket price keeps people away: the engine receives `setPriceSignificance` per kind of citizen, from 0.03 for
  business people to 0.20 for the unemployed; its formula is *unknown*.
- Customer happiness, reputation, attractiveness of stops and vehicles.
