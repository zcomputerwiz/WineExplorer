# Integration lane: suite findings and image checks, 2026-12-17

Written at the owner's request before the usage limit; unfinished items are marked open.

## BXSRV-9 step 3 (hku-routing, Wine 49257825, WE b9ee0282) on an image (open item: F1 read check)

ISO built from WE b9ee0282 with the Wine pin set to 49257825 (local only), zero-input install PASS, fresh overlay per run.

- (d) graceful exit, (e) SIGTERM, (f) session 0 restart then normal exit: the HKCU value and the HKU\<own SID> value are
  both in user.reg afterwards; session 0 also sees the HKU value before the exit. Fixed.
- `reg add HKU\<SID>_Classes\wexprobe` as the user reads back through `HKCU\Software\Classes\wexprobe`. OK.
- F1 descriptors in session 0: HKU\.DEFAULT and .DEFAULT\Software have a Users entry; HKU\S-1-5-18 and
  S-1-5-18\Software have none. OK.
- F1 access check FAILS on the image: a standard user (fresh account, first session) can `reg query HKU\S-1-5-18\Software`.
  Probable cause: that name is answered by the user's own server's local copy (the service profile keys that
  registry.c creates at start), not by session 0's restricted copy. Not repeated with a second standard account after a
  full first session; run the s0_hku suite section to confirm.

## (a) system32\GroupPolicy left by c2_hives, c2_wineboot, c7_msi (open)

- Creator: gpsvc/wexpolicy `archive_file` (src/programs/wexpolicy/main.c ~547) and src/dlls/wexgpstore/native.c ~117-199,
  on purpose, the first time a user's hive is found in session 0.
- The suite already declares it: `section()` calls `sec_leaves system32/GroupPolicy` when the folder did not exist at the
  section's start (comment near test_sysrun_server.sh line 347, B199).
- My run of c2_hives,c2_wineboot,reg_hku with WEX_SECTION_LEFTOVERS=fail on a lab build (Wine e64eb279) reported NO
  GroupPolicy leftover, so X0's report needs their machine's state: likely the folder is created after the section's
  start check (timing: gpsvc runs later than `section_enter`'s test) or c7_msi starts from a state without it.
- Proposed fix (unverified): make the sections declare the leftover unconditionally (`sec_leaves system32/GroupPolicy`
  in c2_hives, c2_wineboot, c7_msi), or delete the folder in `section_leave` when the section's snapshot had none.
  The product should keep creating it.

## (b) reg_hku fails after c2_hives,c2_wineboot (open)

- Failure: `c2_enforced_hku_service_profiles_not_writable_wexstd_64`: HKU\S-1-5-18/19/20 (\Software\WexProbe) and
  HKU\.DEFAULT "cannot be opened for write (error 0)": the standard user can open them for writing.
- Bisect on my lab (WEX_ANY_BUILD=1, WEX_SECTION_LEFTOVERS=fail, Wine e64eb279, i.e. before hku-routing):
  `c2_hives,reg_hku` PASSES; `c2_hives,c2_wineboot,reg_hku` FAILS (reproduced). X0: `c2_wineboot,reg_hku` passes.
  So both sections are needed. Not caused by hku-routing or B302.
- Hypothesis: c2_hives replaces the prefix's system.reg/userdef.reg links and kills the server; c2_wineboot's
  `rm .update-timestamp` + `hold_start` starts wineboot --init again, which re-creates the service profile keys
  (registry.c service_profiles) in a user server whose userdef.reg is a copy, with default descriptors that let Users
  write. reg_hku then runs against that server. Same class as the F1 finding above (the user's own server's local copy
  answers for HKU\S-1-5-18).
- Next step: a debug dump at the start of reg_hku (ps, hive links, server env, userdef.reg) was prepared; the run was
  not finished. Rerun `WEX_SUITE_ONLY=c2_hives,c2_wineboot,reg_hku`, then call
  `hku-routing-probe.exe dacl S-1-5-18 .DEFAULT` as SYSTEM and as the user to see which server answers.
