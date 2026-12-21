## OpenCiM 0.9.5

Preparation only: publication is blocked by the Berlin 24-tram throughput regression. See `docs/RELEASE-0.9.5.md` for validation results and remaining platform checks.

Stabilisation of traffic, save continuity and compatibility with the original game.

- Shared water-path reservations for city ships and passenger boats, including busy docks, bends and continuation after saving and loading.
- Road/tram crossing reservations, protected cab changes and level crossings with gates.
- Accidents, emergency responses and debris continue after saving and loading.
- Improved metro construction, sloping tram termini and native vehicle restoration.
- Corrected depth-sampler bindings when shadows are disabled or underground.
- Dependency licences included in binary packages.

Original game files are required. Campaign completion, exact native-save interoperability and full mod support remain incomplete. Windows, Linux/Steam Deck and physical Intel Mac runtime validation remain pending.

Saves made during an accident use motion extension version 2 and cannot be loaded by OpenCiM 0.9.2 or earlier. Keep a backup before upgrading.

Official macOS packages are signed and notarised when the release workflow has signing credentials. Locally prepared packages use an ad hoc signature and are not notarised.
