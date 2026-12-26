# Updates: a signed repository, installed like Windows does, shared on the local network

Status: design, third version, 2026-12-23, accepted. U1 is written (`installer/update`, `scripts/release/wex-repo.py`) and passes `scripts/lab/updates-u1.sh`; it is not in an image yet. The owner decided the direction the same day: signatures are necessary, the model is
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

| The package packed in independent pieces: one `xz` stream with a block per file (`--block-list`), dpkg 1.22 | installs; when one of five files changes, the other four blocks stay the same, byte by byte; 2 KB more in 15 MB |
| The same with several `xz` or `zstd` streams one after the other | dpkg reads the first one only and fails |
| APT's `mirror+file` list, a helper on the loopback address first, the origin second: the helper has the file; has not; has a changed one | taken from the helper; origin; hash compared, then origin |
| The same, the helper accepts and says nothing (time limit 2 s) | origin after 4 s |
| The same, **nobody listens at the helper's port** | **APT fails**, also with `Acquire::Retries=0` |

The two rows about `archives/` decide where the sharing may sit (section 7): never by putting files there. The row about pieces decides
section 4, the last one a rule in section 7.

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

- **Plain files:** `dists/{stable,testing}/` and `pool/`, made with `reprepro`. Any web server or object store can hold them.
- **Suites:** `testing` is what the lab's machines follow, `stable` what users get. A version moves from one to the other unchanged, bit by bit.
- **`InRelease`:** SHA-256 only, `Acquire-By-Hash: yes`, `Valid-Until` 14 days ahead. A job on the release machine signs it anew every 3 days. An approval covers the packages **and the schedule of their
  phasing** (section 8): the job may change `Phased-Update-Percentage` along that schedule and compares everything else with the approved release; anything else that differs stops it. Setting it to 0 is always allowed. A computer that sees no newer index for two weeks says so (section 6) and does not take an old one.
- **`InRelease` always comes from the origin over TLS.** While no key is stolen the signature is enough; if one is, its thief still has to get an index
  to the computers, and TLS to our own address is the second lock.
- **One release, one source:** all packages of a release (`wineexplorer*`, `wexcomp`, `wineexplorer-session`; the same for `vintner-*` among themselves) have the same `Source` and
  version, and `wineexplorer-session` depends on all the others with `(= version)`. One direction is enough to move them together, and it makes no cycle, which dpkg would break at a place of its own choice. Phasing goes by source, version and machine, so without this a computer could get the new session with the old Wine.
- **The repository tool refuses** a package of ours that provides, replaces or conflicts with a name that is not ours.

### Our own APT configuration

Our source is **not** in `/etc/apt/sources.list.d`. A user's `apt upgrade` would replace Wine under the running session, and an expired index of ours would make their
`apt update` fail. So:

- `/usr/lib/wineexplorer/update/apt.conf` has its own source list, pins, lists and archives. Only our service uses it (section 5). It also reads Debian's sources, for
  dependencies. `APT::Get::AllowUnauthenticated`, `Acquire::AllowInsecureRepositories` and `Acquire::AllowDowngradeToInsecureRepositories` are false there, explicitly.
- **It does not read the system's settings.** APT reads the file named by `APT_CONFIG` first and `/etc/apt/apt.conf.d` after it, so a file there could allow unauthenticated packages again or add a hook. Our file therefore points `Dir::Etc::Parts`, `Dir::Etc::main`,
  `Dir::Etc::Preferences` and `Dir::Etc::PreferencesParts` to paths of ours, and the three settings above are given with `-o` as well, which comes last. Only the user's proxy is taken over, deliberately.
- It shares the system's `Dir::State::status` and `extended_states`, so that "installed automatically" stays right, and waits for the lock (`DPkg::Lock::Timeout`), because of `unattended-upgrades`.
- It asks nothing: `DEBIAN_FRONTEND=noninteractive`, no input, `--force-confdef` and `--force-confold`. `wineexplorer-session` has conffiles, and a question in the offline boot would hang it.
- Its pins: our origin -1, and 500 for our names only.
- It installs our packages and what they need, with `--no-remove`. Debian's other updates stay with `unattended-upgrades`.
- It asks our source first and alone; only that must succeed. Then all of them: when a mirror of Debian does not answer, its lists of the last time stay and `check` says so. A mirror counts as Debian's if the entry names Debian's keyring or its path ends in `/debian`
  or `/debian-security`; the copy we use always names that keyring, so a wrong guess fails the signature.
- `list` tells four states apart: `none`, `due`, `later` (not this computer's turn yet) and `held-back`, with APT's reason, when something our packages need is missing.
- From U5 on `wineexplorer-session` depends on `wineexplorer-archive-keyring`.
- **On the release machine** each source has its own approval and schedule, so Vintner Boot and WineExplorer can go out at the same time, and stopping one leaves the other alone. All commands take one lock: the timer's new signature cannot undo a stop.
- **When the job refuses to sign, a person has to hear of it** (U5), not only a log: after 14 days without a new signature every computer reports that it gets no updates.
- **In the system's configuration our names are pinned to -1 for every origin.** Otherwise any source the user adds could offer a `wineexplorer` with a higher version. The pins in our own
  configuration say what we may deliver; this one says that only we may deliver it. U1 looks at what `apt install`, `apt -f install` and `apt autoremove` do with
  the installed ones then: neither remove them nor refuse unrelated work.
- `Signed-By` in our source names our keyring, `/usr/share/keyrings/wineexplorer-archive-keyring.pgp`; it is valid nowhere else.

### Keys

- **The main key** is the owner's: offline, made and kept by the owner alone, never on a machine that agents use. APT accepts the keys that are in the keyring and does not follow certifications, so
  it is in the keyring from the first release: if both signing keys are gone, the owner can sign an index by hand, and no installed computer is lost.
- **Two signing keys** in the keyring from the first release: one in use, one in reserve in another place. `Signed-By` inside `InRelease` names all three from the first release on, because that field decides who may sign the next
  index. U1 tries the change to the reserve, and to the main key, on a computer that has seen only the first.
- **The release machine** holds the signing key in use, does nothing else and runs no agents. **It builds only a tag that the owner has signed**
  (section 10), because a machine without agents still builds what agents have committed.
- Two machines build and compare before a signature, when the last differences are gone: 57 of 2,893 files differ between two batches today, and 32 of those by at most 64 bytes, to be looked at.
- The same key signs the ISO's `SHA256SUMS`.

## 4. Small updates

`wineexplorer` is one package of 521 MB, so one changed byte costs 521 MB. In this order:

1. **Split:** `wineexplorer-mono`, `wineexplorer-gecko` and `wineexplorer-data` (ICU, NLS tables) change a few times a year. What is only for building (static
   libraries, headers) leaves the package.
2. **Pieces:** `data.tar.xz` is packed as one stream of independent blocks, cut at file boundaries (small files together, large ones alone). dpkg reads it like any other (measured).
   Beside the package lies a list of the blocks with offset, length and SHA-256; the signed index holds the list's hash. The computer takes the blocks it already has from
   the old `.deb`, whatever version that is, fetches the others with HTTP ranges from the origin, and has the new package **bit by bit**. It is then given to APT as a file from the helper of section 7 and checked like
   any other. No script, no packing on the user's computer, no deltas to be made per old version. By the measurement above about 15 MB per update.
   - Time stamps are in the tar, so: unchanged content keeps its time, changed content always gets a new one, and `wine.inf` and `ntdll.so` get a new one in every release, because `wineboot` and the session decide by them whether a prefix has to be updated.
   - The packing (version of `xz`, its settings, the cuts) is fixed on the release machine. A change of it costs one full download, no more.
3. **The old package stays on disk** (about 300 MB after the split), for the pieces and as the way back (section 8). With less than 10 GB free it goes, and the next update is a full one.

Looked at and left: `debdelta` (5 MB instead of 15, but the file holds a script that runs on the computer, it needs one delta per old version, and it has to pack 2.2 GB again with exactly our
compressor) and `zstd --patch-from` (the same packing, and it wants the old file in memory).

## 5. Installing

A running session cannot have Wine replaced under it: programs started afterwards do not match the server that still runs, and session 0 serves every user. So there are two kinds:

- **Debian's packages:** as today, by `unattended-upgrades`, while the computer runs. Our names are pinned away there (section 3).
- **Ours:** downloaded while the computer runs, installed when nothing of ours does, in systemd's offline update (`system-update.target`).

**Before the restart:** the packages are complete and checked, there is space for unpacking twice over, the battery is above 30 % or the computer is plugged in. When there is a network, **the index is asked once more**: what is no longer
offered (a percentage that went to 0) is dropped, so that a computer that has downloaded a bad version does not install it at its next restart. Without a network, or when what answers is not our server, `InstallAtRestart` goes on with what it already downloaded and verified: refusing would gain nothing, because whoever can send a wrong answer can also send none. **It answers when everything is prepared**, not before: the window restarts the computer as soon as it has the answer. `Valid-Until` counts at the download and here, not again in the offline boot: a computer that was off for three weeks
still installs what it had checked.

**In the offline boot**, in this order, each step written to `/var/lib/wineexplorer/update/state` first:

1. The mark is removed (systemd's rule), so that whatever happens the next start is an ordinary one. **If it cannot be removed, nothing is installed and nothing restarts**, because every restart would come back here: the failure screen comes. So the unit has no `FailureAction=` and no `JobTimeoutAction=`; the program orders the restart, and after
   a crash or the time limit `wex-update-end` (`ExecStopPost=`, a shell script) restarts only when the mark is gone.
2. **Everything is checked again, as root, directly before dpkg:** the signature of `InRelease`, the hash of each list, the hash of every `.deb`, Debian's dependencies included. APT itself does not look at files that are already there
   (measured), and after a power cut a file can have its full size and wrong contents.
   **The clock** may be wrong here, and nothing sets it. With an empty battery it says 1970: the index is from the future, and `sqv`, which has no option for the time, calls the key "not live". When the clock is before the time at which the set was made, it is wrong for certain. Only then the dates are judged as at that
   time, and instead of the signature each `InRelease` is compared, bit by bit, with the file whose signature was found good then (`staged/signed.json`, root's like the set). The computer's clock is not touched: if it had been ahead when the set was made, that would spoil a right one.
3. The set to be installed is worked out again without a network. A smaller set is fine, since `unattended-upgrades` may have installed one of the dependencies by now. If something is needed that was not downloaded and checked, nothing is installed and the computer starts normally.
   Other people's packages do not decide: when ours were left broken, APT's repair (`-f install`) is simulated first and refused if it touches anything outside the verified set; when APT refuses because of a foreign package, `dpkg -i` installs the verified files of ours, after a try with `--no-act`. Then the rest of the set follows, a newer
   keyring for example. It counts as installed only when dpkg says that everything promised is there and whole.
4. `dpkg` through APT with our configuration. The packages' own scripts **do not touch the machine's hives**: they leave a mark. `setup-machine-root.sh` needs session 0 for that, which hangs on `multi-user.target` and does not run
   here; root's own server cannot open the machine's keys (B81).
5. **At most two attempts, both in this boot.** If ours stay broken after the second, the version before is installed again there and then (section 8).
6. Restart or turn off, as asked for. "Install and turn off" is a restart into this boot, which ends with off.

**At the next ordinary start** three units run before the logon screen:

- `wex-update-packages.service`, **before session 0**: are our packages whole and of one release? Session 0 and its services require it, through a drop-in. Asking only before the logon screen was too late: after a power cut session 0 opened the machine's registry with a half replaced Wine (seen in the lab, versions V1/V2/V1). It runs once per start
  (`RemainAfterExit=`), because the machine's step and package scripts restart session 0.
- `wex-update-finish.service` does the machine's step once per update, not once per package, and removes the mark. It has `Wants=` and `After=` on `wex-session0.service`, not `Requires=`: the step restarts session 0 itself, and systemd would restart this unit in the
  middle of its work. It also comes after `wex-session0-services.service`, which runs `wineboot --init` on the same hives.
- `wex-update-check.service`, after it, succeeds only if the machine's step is done. A failed step no longer shows in dpkg's state, as it did while the packages did it themselves. It runs the step **once** at most: `wex-update-finish.service` has had its turn in the same start, and the next start has another. The other way, two runs of 15 minutes and 35 minutes for the unit, would keep a person
  before a dark screen for 50 minutes in one start. In Safe Mode, which leaves `finish` out, this is the only run; so it is ordered after session 0 as well.
- `lightdm.service` has `Requires=` and `After=` on the last, through a drop-in; "before" alone would not hold it back when the check fails. Safe Mode starts `display-manager.service` too and is held in the same way.

**How our packages are judged.** dpkg's error flag and state word, asked with `dpkg-query`, which reads an interrupted run's journal too. `ok` with `installed` or `triggers-*` is good, `config-files` and `not-installed` are "not there", everything else is broken. The wanted word (`hold`) says nothing. Only ours are asked. The desktop's three (`wineexplorer`, `wexcomp`,
`wineexplorer-session`) decide about the start; the keyring and Vintner's packages are repaired like them but never hold anybody back.

**A set that is there is not a set that waits.** `staged/` stays after a successful update, because the next way back is made of it. It is installed by itself only when none of our installed packages is newer than it and it has the packages that are broken. If somebody has installed something newer by hand since, session 0 may have run with that, and
then only a person may go back; "Try again" does not go back under that name either. In the repair path `dpkg` gets no package that is installed in a higher version, and `--refuse-downgrade`. Only an order to go back goes down.

**What is counted, and where.** `offline-record` belongs to `wex-update-offline` alone; the service writes its `state` file from memory and could bring an old number back. There are numbers for installing, going back, the machine's step, and one for the restarts that a check has ordered, whatever the others say. Each is written, with `fsync`, before the attempt.
**No record, no attempt and no restart.** Only a healthy start sets them back.

#### What the checks do

They must never lock anyone out of a computer whose packages are fine:

| Condition | Action | Then |
|---|---|---|
| Packages whole, one release | Nothing | Starts |
| No `state` file, a damaged one, a full or read-only disk | A warning at most; the machine's step is also done when its attempt cannot be recorded, since it restarts nothing | Starts |
| `dpkg-query` does not work | If nothing was being installed: a warning. If something was: the failure screen | Starts / screen |
| Root-owned `/etc/wineexplorer/update/mixed` | The versions are not compared (lab machines) | Starts |
| Somebody else's package broken, or a trigger of ours waiting for it | Ignored | Starts |
| Only the keyring or a package of Vintner's broken | Repaired as below; at the end a warning | Starts |
| Ours broken and another program works with dpkg | Waits up to 10 minutes; never restarts while it runs | As below, or the screen |
| Ours broken or of two releases | `dpkg --configure -a` (its exit code is no answer), then the staged set again in an update boot while attempts are left, then the version before if session 0 has not run with the new one | Never on a mixture: session 0 does not start either |
| The same, but something of ours is newer than the staged set, or the broken package is not in it | `dpkg --configure -a`, no restart, nothing older | Screen |
| Going back was cut off | It goes on, never forward to the version that was given up | Starts with the version before |
| The number cannot be written or read | No restart, no attempt | Screen, with "Go back" gray |
| Machine's step not done | Once more in the same start | Starts / screen |
| Session 0 is started again later in the same start | Not held back: a package's script does it in the middle of an installation | Starts |

**The failure screen** (`wex-update-failed.service`, `wex-advanced-options --update-failed`) replaces `rescue.target`, where a person with our Setup only learns that root's account is locked. It is a service on tty1, so the network and ssh stay up. It says what happened and offers: *Try again* (one attempt more, not two), *Go back to the version before* (gray with
the reason when there is none; asked once more, with what it costs; written into the history), *Start without WineExplorer* (an ordinary logon on tty1, `sudo` works from there) and *Switch off*. When only the mark cannot be removed and the packages are whole, it also offers to start WineExplorer without the update, or that computer could never be used. No root shell,
no choice taken by a countdown. While our packages may be half replaced it imports nothing of ours; if it cannot be shown at all, an ordinary logon comes.

**What a session may ask for.** A small service of ours, `wex-update.service`, on the system bus: `Status`, `Check`, `Download`, `InstallAtRestart(restart | off)`, `Cancel`. No names, no paths, no addresses in any call. It runs `apt-get` as a child with the
fixed configuration. The four modes (section 6) are for administrators, the rest for who is logged on at the computer. PackageKit was looked at and left: it offers every session calls with names, paths and flags, and in April 2026 one of them made any local
user root (CVE-2026-41651). `49-wexsetup.rules` still allows all of PackageKit's actions to Setup's account; that line goes if nothing uses it.

**The service ends when it is idle, and nobody who only listens may start it again.** D-Bus starts it for a call, and it leaves a minute after the last one. So a client asks `Status()` when it opens, after `Changed`, and when an owner of the name *appears*; it does nothing when the owner
goes. Otherwise the shield would answer every end with a call that starts the service again, for ever. The service in turn sends `Changed` only for a change, never when it starts or ends. The other way, a service that stays while a shell listens, would keep a root process running on every computer all day for an icon.

**Vintner:** a boot into `system-update.target` never reaches `boot-complete.target`, so a generation that is not yet GOOD uses up one of its tries there. U2 looks at a kernel update in the same restart. To be tried as well: `systemctl soft-reboot` into the update,
which needs no firmware, no boot menu and no try, and makes "turn off" one start shorter, if the generator for offline updates runs then.

Our screen says "Installing updates, 2 of 3. Do not turn off your computer".

## 6. What people see

- **Control Panel, Automatic Updates** (`wuaucpl.cpl`) and the tab in System Properties, with Windows' four choices: automatic (every day at a time), download and let me choose, tell me only, off.
  They map to `APT::Periodic` and one setting of ours. Setup's page keeps its two.
- **The shield in the notification area:** updates are ready; installing needs a restart; updates are off; **no new index for 14 days**.
- **Start, Turn Off Computer:** "Install updates and turn off" while some are ready, with "Turn off" beside it. Never a restart without being asked, and never
  while a program is full screen.
- **Windows Update** in the Start menu opens the list: name, version, what is new, size, history. `Microsoft Update` as a word or a sign is not used.
- **Programs that ask** through `wuapi` (`IAutomaticUpdates`, `IUpdateSearcher`) get true answers about on, off and restart needed, later.

## 7. Sharing on the local network (second stage)

**The rule:** another computer is a slower or faster server and nothing more. What it gives goes through APT's own download, which compares the hash with the signed index. It is never put into `archives/` (measured, section 1).

- **Fetching:** APT's own mirror list does the choosing: `http://127.0.0.1:PORT/` first and for packages only, the origin over TLS second (`mirror+file`). Measured: a file the helper does not have, or has changed, comes from the origin; the index never goes to the helper.
  **If nobody listens at the port, APT fails instead of going on.** So systemd holds the port (socket activation), and when a download fails with the helper, `wex-update.service` repeats it without.
- **The helper** (`wex-update-share`, a user of its own, in systemd's sandbox) looks in its own folder first (that is where a package put together from pieces lies), then asks the computers it knows for `GET /sha256/HASH`: at most 300 ms for the first answer, a minimum speed after that. A file with a wrong hash is thrown away and
  that computer is not asked again for a day.
- **Serving:** the same service answers `GET` and ranges for `/sha256/HASH`, for files that the **current** signed index of **our** source names, and nothing else: no list, no names, no upload. Debian's packages are left out at first, because asking for them tells the network which programs a computer has. At most four at a time and half of the link.
- **Finding each other:** DNS-SD through Avahi, `_wexupdate._tcp`. Our image publishes nothing today (`disable-publishing=yes`, hook `0510`). That becomes `no`, with `publish-addresses`, `-hinfo`, `-workstation` and `-domain` set to `no` explicitly, and the bus policy allows `EntryGroupNew` to this
  service's user only; otherwise any user's program could publish. The service publishes a random host name and its address in the same group, on the one interface of the user's own network. Hook `0510` checks all of these lines.
- **When:** only in a network that the user has called their own. We ask once per network, "Share updates with other computers on this network?"; nobody asked means no. A network is known by its saved Wi-Fi connection, a wired one by the MAC address of its gateway, since all wired ones look the same otherwise. Never over
  a VPN, on a metered connection or on battery, and never beyond the local network.
- **What it reveals:** who asks for a file shows the network that it is about to install it, and who has it shows that it is up to date. That is why there is no list, and why public networks are left out.

For a company or a school one computer with `apt-cacher-ng` does the same job today; the policy "specify intranet update service location" can point to it.

## 8. Going wrong

- **Phasing:** `Phased-Update-Percentage` in the index: 5 % on the first day, 25 % on the second, all on the fourth. The computer decides by a number from its machine ID, nothing is reported to us. APT 3.0.4 knows the
  field; whether `apt-get` follows it with our configuration is part of U1.
- **Stopping:** the percentage goes to 0. APT holds a computer back when its number (0 to 100) is *above* the percentage, so at 0 % 8 of 600 computers still took the release; `wex-update-apt` leaves out what our index has at 0 % for everybody. **Taking back** for everybody: the good contents are released again under a higher version number, because APT does not go back by itself.
- **On one computer:** after two starts that did not reach the desktop following an update, the recovery console offers "Remove the last update". What the last update changed is written down (ours, Vintner's, or both), and exactly that is taken back from the kept packages; Debian's dependencies stay, and so does our keyring: an older one may not know the key that
  signs the index now, and that computer would never get an update again.
  - **By itself, until session 0 has run with the new version.** Up to there nothing has written with it, so going back is safe without any condition on data. It happens in the same update boot, after the second failed attempt, or after a power cut at the early check. Once per update, recorded before it starts; the set complete and its hashes right; no kernel, headers
    or DKMS. A script that always fails therefore costs one update boot and ends at the logon screen of the version before.
  - **After session 0 has run with the new version: never by itself.** That would need a copy of the machine's data from before, which is for later.
  - **After a logon screen was shown: only by hand**, with the sentence that settings made since then may be lost or not understood.
  - The shield says once to each user that the update was taken back (`error_code` `taken_back`), and Windows Update shows it until the next good check.
  - `previous/` holds exactly what was installed when the new set was staged, taken from the last staged set, which stays for this. Their index has expired by the time they are needed. So their hashes are in its manifest, readable and writable by root only, from when they were checked for the first time, and are compared with that.
  - **The first update after an installation has no way back**, because no `.deb` of the installed version is on the computer: they were never in our cache. If that update fails for good, the failure screen is all there is. **This has to be decided before U5** (section 10, point 5). Proposal, not built: Setup copies the `.deb` files of our packages (three, the keyring, Vintner's; about 520 MB, 300 after the split of U4) from the medium's pool to `/var/lib/wineexplorer/update/keep/archives` and writes
    `keep/manifest.json` with name, version, size and SHA-256 for each, both root's. `wex-update-apt stage` already takes them from there into the first `previous/` and removes the folder. With less than 10 GB free Setup leaves it out.
  - The version that was removed is written down and **refused from then on**; otherwise the next night installs it again. A higher one is taken.
- **What a release has changed stays changed** when its packages go: the machine's hives, the accounts map, the protected records, the prefixes of the users. So this is a rule for every release: **a new format may be written only if the stable release before can read it.** A new format thus needs two releases, one that
  reads it and one that writes it. U2 tests going back, with a session of the old release on data the new one has written; from then on that test belongs to the check of every release.
- **We learn of trouble** from people only: there is no telemetry.

### Agreed with Vintner Boot, 2026-12-25

Proposals of both sides, not decisions of the owner. Vintner's part is written there; "exists" is said where it does.

- **Sources:** all `vintner-*` packages have one source name (`vintner-boot`) and one version (exists). APT puts a computer into a group of the phasing by source, version and machine, so for the four days of a release a computer can have the
  new WineExplorer with the old Vintner Boot or the other way round. **Both orders have to work**, and both belong to the check of a release. Between the two sources there is no versioned dependency except a lowest version that the
  last stable release already has. U2 tests a package that is held back by one.
- **Status:** `vintner status --json` (exists, format 1; fields are only added, so look whether one is there). To come: whether the installed package's recovery and loader are in place, waiting, on trial or given up, and that a restart is needed,
  with the reason as a word of a fixed list.
- **The update boot costs no try:** a small unit of Vintner's in `system-update.target` gives the try back and does not mark the generation GOOD. `wex-update` is ordered after it. Before that unit exists such a boot does cost a try.
- **Scripts in the update boot:** `vintner-core` only enables units there. Its recovery and loader update themselves at the shutdown after the first healthy ordinary start. An interrupted dpkg run gets `dpkg --configure -a` first, then the same files again.
  Not tested in a real `system-update.target`; Vintner Boot adds that test, with a power cut.
- **Generations:** an update of Vintner alone makes a new generation too, because an initramfs differs each time it is made; with a kernel in the same run there are two, and the later one, which has everything, is tried first. So generations are
  not counted by us. One per run is planned on their side; we do not set `SOURCE_DATE_EPOCH`.
- **Going back:** the older packages may be installed again. The manifest is the limit: Vintner refuses one with a field that it does not know. So the rule of section 8 holds for it from the first release on: a new field is written one stable
  release after the one that can read it.
- **"Remove the last update" happens in an update boot of the installed system.** The recovery console mounts the root for writing, writes the order and the `/system-update` link, and **last** sets `vintner next-boot generation N` (exists, for one
  boot), so that the request never exists without the order. N is `newest_good` of `vintner status --json`; `next-boot previous-good` is something else, a GOOD one older than the newest generation. The try is given back only to a boot that was
  counted, so a FAILED generation does not look good again afterwards. The program in a recovery image can be older than the installed one, for years in the backup image: Vintner makes `next-boot` and `status` read a manifest with
  fields they do not know, as `bless --recovery` does already, before the first release.
- **Recovery itself takes the packages back only if that boot fails as well, and only when three things are given;** until then it refuses: `vintner publish` does nothing inside recovery (to come: exit 0 and a message when the command line has
  `vintner.recovery=`); no kernel, headers or DKMS package is in that step and nothing changes `/lib/modules`, so the images on boot storage still match the root; the installed system publishes once after its next good start (Vintner's service).
- **Version:** the time of the commit, so it rises; for older contents under a higher number `VINTNER_VERSION` replaces it.

## 9. Order of work

| Step | What | Done when |
|---|---|---|
| U1 | One source and exact dependencies for a release; repository tool with test keys; our own APT configuration, pins in both; `testing` in the lab | a lab machine downloads one batch after another with our configuration alone; `apt upgrade` leaves ours alone; a changed package, list, index, an old index, a wrong key and a foreign `wineexplorer` of a higher version are each refused; a file in `/etc/apt/apt.conf.d` that allows unauthenticated packages changes nothing for us; `apt install`, `-f install` and `autoremove` neither remove ours nor stumble over them; the job changes only the percentage; change to the reserve key and to the main key on a computer that knew only the first |
| U2 | `wex-update.service`, the offline installation, the machine's step at the next start, going back | both firmwares; hives, descriptors and the elevation value are right afterwards; power cut at five moments, two of them while unpacking; a full disk; a package that fails; `unattended-upgrades` in between; a kernel update in the same restart; a failed machine step; a percentage that goes to 0 between download and restart; three weeks switched off; Safe Mode; an old release on the data of the new one |
| U3 | Automatic Updates page, shield, Windows Update list | drives U1 and U2 in the lab, X11 and Wayland, standard user and administrator |
| U4 | Split of the package | the update from an unsplit version leaves nothing behind |
| U5 | The owner's keys, the server, the release machine, the first `stable` | an update on a computer outside the lab |
| U6 | Pieces | a normal update under 20 MB, from the last version and from one three versions old; a wrong old package, a damaged list and a server without ranges lead to the full package |
| U7 | Sharing | three machines, one download; a machine that lies, is slow or vanishes costs time only; a helper that is dead stops nothing; nothing is announced in a network nobody was asked about |

U1 to U5 before the first release, U6 and U7 after it. U4 before U5, since the split is easier while no user has the big package. The packing of U6 is worth doing with U4, so that the first release can be the first old package.

## 10. For the owner to decide, none of it before U5

1. **The address.** It is written into every installed computer, so it should be a name that belongs to you, whoever stores the files.
2. **Where the files lie.** About 3 GB, and per computer and update 521 MB without pieces, about 15 MB with them. The place must serve HTTP ranges. To be compared then: an object store without
   fees for traffic, a release page of a code host, a small server of your own.
3. **The keys:** the main key on a hardware token or an encrypted stick, with a copy in a second place.
4. **Who releases:** the proposal is that the release machine builds only what you have signed (a signed tag), so that nothing reaches users without you, whatever agents have committed. That costs you one signature per release.
5. **A way back for the first update** (due before U5, because it is Setup that has to do it, and computers installed without it never get it for their first update). Setup leaves its three files, `wineexplorer`, `wexcomp` and `wineexplorer-session`, in `/var/lib/wineexplorer/update/keep/`: about half a gigabyte on every computer until the second update has come
   (300 MB after the split of U4). Without it, a first update that fails ends at the failure screen, with "Go back" gray. Proposal: yes, except with less than 10 GB free. The update service can use the folder already (section 8).

## 11. Open, to be measured in U1 and U2

- ~~Does `apt-get` with our own configuration follow the phasing?~~ Yes, with three conditions found in U1 (APT 3.0.4): `Dir::Etc::machine-id` must be set, because APT looks for the ID beside `Dir::Etc` and without one takes every phased update at once; only `upgrade` follows it, a package named to `install` comes at any percentage, so our program asks a simulated `upgrade` first and then installs what is due by name; in a chroot everybody is due. U2 found that APT takes the sandbox of `wex-update.service` for a chroot, because `ischroot` compares the mount name space with that of process 1: every computer took every release at once, a stopped one too. Our configuration therefore answers for `ischroot`. At 5 %: 5 of 60 computers, always all three packages; at 0 %: none.
- Does the generator for offline updates run after `systemctl soft-reboot`?
- Do Vintner's tries and "did not start successfully" stay right over an offline update?
- How are the files cut into blocks so that few change and the package does not grow: by size, or by module?

### Stage U2: what is written and tested (`copilot/updates-service`)

| Part | Files | Tested | Notes |
|---|---|---|---|
| The service `org.wineexplorer.Update1` | `tools/wex-updated/wex-updated.c`, `installer/dbus/org.wineexplorer.Update1.*`, `installer/polkit/org.wineexplorer.update1.policy`, `installer/systemd/wex-update.service`, `wex-update-auto.*` | `scripts/test_update_service.py`, `_r2.py`, `_r3.py`; in the lab for cases 10 and 30 | Off by default (`docs/UPDATES_U2_STATUS.md` on D-Bus activation) |
| Offline installation, checks, going back | `installer/update/wex-update-offline`, `wex-update-end`, `installer/systemd/wex-update-{install,packages,finish,check}.service`, `installer/systemd/dropins/{lightdm-wex-update-check,session0-wex-update-packages}.conf` | `scripts/test_update_offline.py` and the lab | Not enabled |
| The failure screen | `scripts/wex-advanced-options.py --update-failed`, `installer/systemd/wex-update-failed.service` | `scripts/test_safemode.py` and the lab, each choice through the console | Started only by the units above |
| APT's part | `installer/update/wex-update-apt` | `scripts/test_updates_repo.py` and the lab | |
| Real starts | `scripts/lab/updates-u2.py` | Table in `docs/UPDATES_U2_STATUS.md` | Session 0's real units with a stand-in program |
| The windows | `scripts/updates-window-check.sh`, `scripts/updates-idle-check.sh` | See the status document | |
| A real installed machine with both firmwares, Vintner's tries, a kernel in the same restart, Safe Mode, `soft-reboot`, the old release on new data | | **Not tested** | Needs an installed VM |
