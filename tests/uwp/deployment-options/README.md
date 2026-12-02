<!-- SPDX-License-Identifier: GPL-2.0-or-later -->
<!-- Copyright 2026 WineExplorer contributors -->

# B229 N2: where does Windows refuse `DeploymentOptions.DevelopmentMode`?

Question: does Windows refuse `DeploymentOptions_DevelopmentMode` with `E_INVALIDARG` only in
`PackageManager.AddPackageAsync`, or in the other install entry points too?

`n2-probe.ps1` is a black-box probe: only exported WinRT calls, made through the PowerShell 5.1 projection,
with a `file:///` Uri that does not exist, so nothing installs, stages or registers. Each call is made with
`DeploymentOptions.None` (baseline) and with `DevelopmentMode` (or `DeveloperMode = true` for the `*ByUriAsync`
option classes), against a bogus `.appx` Uri and a bogus `AppxManifest.xml` Uri. For each call the probe
records the HRESULT the call threw (or the operation's error), at 64 and 32 bits.

```
powershell.exe -NoProfile -File n2-probe.ps1 out.tsv                                          # 64 bit
%SystemRoot%\SysWOW64\WindowsPowerShell\v1.0\powershell.exe -NoProfile -File n2-probe.ps1 out.tsv   # 32 bit
```

Captured results: `results/n2-x64.tsv`, `results/n2-x86.tsv`. Host: Windows 11 Home 10.0.26300.10075.
Every call threw at the call itself (none returned an operation), so the HRESULT is the immediate one.

## Result (bogus `.appx` Uri; the manifest Uri is explained below)

| Entry point | None (baseline) | DevelopmentMode |
|---|---|---|
| `AddPackageAsync` (3, 4 and 7 arguments) | 0x80073CF0 (package could not be opened) | **0x80070057** "Invalid deployment options were provided to the function." |
| `StagePackageAsync` (3, 4 and 7 arguments) | 0x80073CF9 (install failed) | **0x80070057** "Invalid deployment options were provided to the function." |
| `UpdatePackageAsync` | 0x80073CF0 | **0x80070057** "Invalid deployment options were provided to the function." |
| `RequestAddPackageAsync` (with and without a volume) | 0x80073CF0 | **0x80070057** "The parameter is incorrect." |
| `AddPackageByUriAsync` (`AddPackageOptions.DeveloperMode`) | 0x80073CF0 | **0x80070057** "The parameter is incorrect." |
| `StagePackageByUriAsync` (`StagePackageOptions.DeveloperMode`) | 0x80073CF9 | **0x80070057** "The parameter is incorrect." |
| `RegisterPackageAsync` | 0x80070057 (not a manifest file name) | 0x80070057 (same, not a refusal of the option) |

Windows refuses `DevelopmentMode` with `E_INVALIDARG` in every package-install path, not only `AddPackageAsync`.
The only entry point that accepts it is the registration one, which is what the option is for
(`RegisterPackageAsync`, `RegisterPackageByUriAsync` with a manifest Uri: 0x80073CF0 file not found, so the option
passed validation).

The overloads that take a target volume (`AddPackageAsync(..., volume)`, `StagePackageAsync(..., volume)`; in the
C++ projection `AddPackageToVolumeAsync` and `StagePackageToVolumeAsync`) refuse `DevelopmentMode` like the others.

## Notes and caveats

- The text is only different for the older entry points ("Invalid deployment options"); `RequestAddPackageAsync` and
  the `*ByUriAsync` calls give the bare "The parameter is incorrect."
- A bogus manifest Uri is not informative for the install paths: even `None` gives 0x80070057 there ("This function
  takes a package, not an AppxManifest.xml file"). Compare with the `.appx` rows. For the registration calls the
  manifest Uri is the informative one.
- 64 versus 32 bit differs only for the baseline of the calls that take a target volume (and `RequestAddPackageAsync`
  with the default volume): the 32-bit process gets 0x80070490 (element not found) with `None` where the 64-bit one gets
  0x80073CF0/0x80073CF9. With `DevelopmentMode` both bitnesses give 0x80070057, so the options check comes first.
- Two 64-bit runs gave identical results.
