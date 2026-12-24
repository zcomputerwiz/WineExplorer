# Updates: a signed repository, installed like Windows does, shared on the local network

Status: design, 2026-12-23, for review. Nothing is built. The owner decided the direction the same day: signatures are necessary, the model is
Microsoft's update service including the sharing between computers, first the signed repository, then the sharing.

## 1. What exists

- **Our image:** `unattended-upgrades` with Debian's sources; Setup's page "Help protect your PC" turns it on or off
  (`installer/scripts/wex-oobe.sh`, `20auto-upgrades`). WineExplorer's own packages and Vintner Boot have no source: an installed computer never
  gets a newer one. "Windows Update" in the classic Start menu runs a `wupdmgr.exe` that does not exist, and Automatic Updates is missing
  in Control Panel (`docs/CONTROL_PANEL.md`, `docs/DEAD_CONTROLS.md`).
- **Debian:** a repository is trusted through its index. `InRelease` is signed and holds the hashes of the package lists, the lists hold the
  hash of each package. `Valid-Until` and `Date` stop an old index from being offered as new, `Acquire-By-Hash` stops a half-updated mirror
  from failing, `Signed-By` binds a source to its keys (<https://wiki.debian.org/DebianRepository/Format>). Server, mirror and network need
  not be trusted.
- **Windows, Delivery Optimization** (Microsoft's documentation, read 2026-12-23,
  <https://learn.microsoft.com/en-us/windows/deployment/do/delivery-optimization-workflow> and `.../waas-delivery-optimization-reference`):
  computers behind one public address share by default. Hashes of the pieces (typically 1 MB) come from Microsoft over TLS; a bad piece is
  thrown away and a computer that sends several is left alone for some hours; the caller checks the signature at the end. It uses at most
  20 % of the disk, keeps files 3 days, shares nothing on battery or over a VPN unless allowed, and finds the others through a cloud service, on
  Windows 11 also through DNS-SD.
- **On Linux:** `apt-p2p` left Debian in 2017 and `debtorrent` is older still. In use are caches that one computer runs for the others (`apt-cacher-ng`,
  found by `auto-apt-proxy`), and `pacredir` for Arch Linux (GPL-3.0): the computers of a network find each other by mDNS and give each other
  packages they already have, without any trust, because the package manager checks the signatures. That is the closest to what we want.
- **Installing while nothing runs:** systemd's offline updates (`system-update.target`) and PackageKit's use of them, as Fedora and GNOME have it.

### Measured, 2026-12-23

| What | Result |
|---|---|
| `wineexplorer_*.deb` of batch 1267 | 521 MB; 2,893 files, 2,213 MB unpacked |
| Changed against batch 1266 | 57 files, 47 MB unpacked, 15 MB packed (`xz -3`) |
| The same as a delta, `debdelta` 0.70 with xdelta3 | 5.0 MB, made in 508 s at nice 19 on a busy machine |
| Largest unchanged parts | Mono and Gecko installers 192 MB, ICU 152 MB |
| APT 3.0.4: a package file of the right size but with changed content lies in `archives/` | **taken without a check** |
| APT 3.0.4: the same file comes from a server | refused, "Hash Sum mismatch" |

The last two rows decide where the sharing may sit (section 7): never by putting files into `archives/`.

## 2. What it has to do

1. An installed computer gets new versions of WineExplorer and Vintner Boot by itself, and only ones we have signed.
2. Whoever controls the server, the network or another computer on it can at most delay an update. They cannot have anything installed,
   nor hold a computer on an old version without its noticing.
3. The front is Windows': four choices, a balloon, "Install updates and turn off".
4. An update never breaks a running session, and a power cut in the middle does no lasting harm.
5. A bad version reaches few computers, can be stopped, and can be taken back on a computer that has it.
6. A usual update is a few MB, not 521.

Not in it: updates of Debian's packages from us (they stay with Debian and its signatures), drivers, Windows programs, Store packages, an
upgrade to the next Debian release (a later design), serving anything over the internet from a user's computer.

## 3. The repository

- **Plain files:** `dists/{stable,testing}/` and `pool/`, made with `reprepro`. Any web server or object store can hold them. TLS is used, but nothing
  depends on it.
- **Suites:** `testing` is what the lab's machines follow, `stable` what users get. A version moves from one to the other unchanged, bit by bit.
- **`InRelease`:** SHA-256 only, `Acquire-By-Hash: yes`, `Valid-Until` 14 days ahead, `Signed-By` with the fingerprints. The release machine signs
  it anew every 3 days, so a computer that sees no newer index for two weeks says so (section 6) and does not take an old one.
- **The source** on the computer: `wineexplorer.sources` (deb822) with `Signed-By: /usr/share/keyrings/wineexplorer-archive-keyring.pgp`. The key is
  valid for this source alone, not for Debian's.
- **Only our names:** `preferences.d/wineexplorer` gives the origin priority -1 and 500 for `wineexplorer*`, `wexcomp` and `vintner-*`. So a mistake of
  ours never replaces a package of Debian's. It is no protection against a stolen key: our own packages run scripts as root.

### Keys

- **The main key** is the owner's: offline, made and kept by the owner alone, never on a machine that agents use. It only certifies the signing keys.
- **Two signing keys**, both in the keyring package from the first release: one in use, one in reserve in another place. If the first is lost or
  stolen, the reserve signs, and the next `wineexplorer-archive-keyring` drops the old one. Without a reserve in the field, a lost key means that no
  installed computer can ever be reached again.
- **The release machine** holds the signing key in use, does nothing else and runs no agents. What it signs, it has built itself or
  compared: most of a build is reproducible today (57 of 2,893 files differ between two batches, and 32 of those by at most 64 bytes, to be
  looked at). When the last differences are gone, two machines build and the signature needs two equal results.
- The same key signs the ISO's `SHA256SUMS`.

## 4. The packages

`wineexplorer` is one package of 521 MB, so one changed byte costs 521 MB. In this order:

1. **Split:** `wineexplorer-mono`, `wineexplorer-gecko` and `wineexplorer-data` (ICU, NLS tables) change a few times a year. What is only for building (static
   libraries, headers) leaves the package.
2. **Deltas:** beside a package lie deltas from the last three stable versions. The computer puts the new package together from the old one and the
   delta. The result has to be the signed package **bit by bit**, and APT checks it as if it had come from the server (section 7), so the
   delta needs no trust for what it produces. It does need it for what it runs: a `debdelta` file holds a script. So the signed index lists the
   deltas' hashes, a delta is checked before it is opened, and it is applied by a user of its own without network and without rights
   elsewhere. If that is more than we want, a format of our own without a script is small: `zstd --patch-from` over the unpacked `data.tar`, and the packing
   repeated with fixed settings.
3. **The old package stays on disk** (about 300 MB after the split) as the base for the next delta and as the way back (section 8). With less than 10 GB free it goes,
   and the next update is a full one.

## 5. Installing

A running session cannot have Wine replaced under it: programs started afterwards do not match the server that still runs, and session 0
serves every user. So there are two kinds:

- **Debian's packages:** as today, by `unattended-upgrades`, while the computer runs.
- **`wineexplorer*`, `wexcomp`, `vintner-*`:** downloaded and checked while the computer runs, installed when nothing of ours does. We take systemd's offline update for
  it: the computer restarts into `system-update.target`, only the installation runs there, then it restarts or turns off, whichever was asked for.
  - Our screen says "Installing updates, 2 of 3. Do not turn off your computer".
  - Before it starts: enough disk space, not on a battery below 30 %, all packages complete and checked again.
  - `system-update.target` removes its own mark first, so a failure leads to an ordinary start and never to a loop.
  - After a power cut the next start runs `dpkg --configure -a` and tries once more; then it goes on with what is installed and says so.
  - Vintner's own steps (loader and recovery images at shutdown) stay as they are.

Session 0 never does root's work here. The work belongs to a system service with a D-Bus interface: **PackageKit** (1.3.1 in trixie) has downloading only, the offline update, polkit
actions and progress, and `wexhost` talks to it. To be tried first, because it saves us a daemon that runs as root: whether it leaves our pinning and
the phasing alone, and whether it can be kept to our packages. If not, a small service of ours over `libapt`, with the same few calls.

## 6. What people see

- **Control Panel, Automatic Updates** (`wuaucpl.cpl`) and the tab in System Properties, with Windows' four choices: automatic (every day at a time), download and let me choose, tell me only, off.
  They map to `APT::Periodic` and one setting of ours. Setup's page keeps its two.
- **The shield in the notification area:** updates are ready; installing needs a restart; updates are off; **no new index for 14 days**.
- **Start, Turn Off Computer:** "Install updates and turn off" while some are ready, with "Turn off" beside it. Never a restart without being asked, and never
  while a program is full screen.
- **Windows Update** in the Start menu opens the list: name, version, what is new, size, history. `Microsoft Update` as a word or a sign is not used.
- **Programs that ask** through `wuapi` (`IAutomaticUpdates`, `IUpdateSearcher`) get true answers about on, off and restart needed, later.

## 7. Sharing on the local network (second stage)

**The rule:** another computer is a slower or faster server and nothing more. What it gives goes through APT's own download, which compares the hash with the
signed index. It is never put into `archives/` (section 1, measured).

- **Fetching:** `wex-update-proxy`, on the loopback address only, is the proxy for our source and Debian's (`Acquire::http::Proxy::HOST`). For
  each file whose hash is in a list that APT has verified it asks the computers it knows for `GET /sha256/HASH`, for at most 300 ms, and takes the origin (TLS) if none has it.
  `InRelease` always comes from the origin. A file with a wrong hash is thrown away, that computer is not asked again for a day, and the origin is
  used at once. Whole files, no pieces: with deltas nearly all are small, and a local network is fast.
- **Serving:** `wex-update-share`, a user of its own, in systemd's sandbox, reads one folder. It answers `GET` and ranges for `/sha256/HASH`, for files that the **current** signed index names, and nothing else: no list, no names, no upload. At most four at a time and half of the link.
- **Finding each other:** DNS-SD, `_wexupdate._tcp`, with a random name that changes daily. Our image makes Avahi publish nothing at all
  (hook `0510`, for good reasons: neither name nor address). This needs an exception that publishes this one service and a random host name, and nothing else of the computer.
- **When:** only in a network that the user has called their own. We ask once per network, "Share updates with other computers on this network?", with
  No as the answer in networks nobody was asked about. Never over a VPN, on a metered connection or on battery. Never beyond the local network: no
  service of ours in the middle, no port opened in the router.
- **What it reveals:** who asks for a file shows the network that it is about to install it, and who has it shows that it is up to date. That is why there is no list, and why public networks are left out.

For a company or a school one computer with `apt-cacher-ng` does the same job today; the policy "specify intranet update service location" can point to it.

## 8. Going wrong

- **Phasing:** `Phased-Update-Percentage` in the index: 5 % on the first day, 25 % on the second, all on the fourth. The computer decides by a number from its machine ID, nothing is reported to us. APT 3.0.4 knows the
  field; whether Debian's defaults and `unattended-upgrades` follow it has to be tried.
- **Stopping:** the percentage goes to 0. **Taking back:** the good contents are released again under a higher version number, because APT does not go back by itself.
- **On the computer:** after two starts that did not reach the desktop following an update, the recovery console offers "Remove the last update", which installs the
  kept package (section 4.3). It is by hand in the first version.
- **We learn of trouble** from people only: there is no telemetry.

## 9. Order of work

| Step | What | Done when |
|---|---|---|
| U1 | Repository tool with test keys; `testing` on the lab network; source, keyring, pinning in the packages | a lab machine goes from one batch to the next by `apt` alone; a changed package, list, index, an old index and a wrong key are each refused |
| U2 | Offline installation with our screen; "Install updates and turn off" | both firmwares; power cut at five moments; a full disk; a package that fails; an open session with unsaved work is asked |
| U3 | Automatic Updates page, shield, Windows Update list | drives U1 and U2 in the lab, X11 and Wayland, standard user and administrator |
| U4 | Split of the package | the update from an unsplit version leaves nothing behind |
| U5 | The owner's keys, the server, the release machine, the first `stable` | an update on a computer outside the lab |
| U6 | Deltas | a normal update under 20 MB; a wrong base, a damaged and a foreign delta lead to the full package |
| U7 | Sharing | three machines, one download; a machine that lies, is slow or vanishes costs time only; nothing is announced in a network nobody was asked about |

U1 to U5 before the first release, U6 and U7 after it. U4 before U5, since the split is easier while no user has the big package.

## 10. For the owner to decide, none of it before U5

1. **The address.** It is written into every installed computer, so it should be a name that belongs to you, whoever stores the files.
2. **Where the files lie.** About 3 GB, and per computer and update 521 MB without deltas, a few MB with them. To be compared then: an object store without
   fees for traffic, a release page of a code host, a small server of your own.
3. **The keys:** the main key on a hardware token or an encrypted stick, with a copy in a second place.

## 11. For the reviewer

- PackageKit or a service of our own (section 5): which has less that runs as root for a request from a session?
- Deltas: `debdelta` with its script in a sandbox, or our own format?
- The exception in Avahi: one service with a random host name, or a responder of our own that knows nothing but this service?
- Pinning by name: is there a way for a package of ours to pull in one from our source that should come from Debian?
