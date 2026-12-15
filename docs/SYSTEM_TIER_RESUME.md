# System tier, Group Policy, enforced elevation: where to resume

Rewritten 2026-12-14 by the orchestrator. The 2026-11-13 version of this file (a resume point for the system tier
session when its usage limit was near) is out of date; it is in git history. The current record is:

- [SYSTEM_TIER_WORK_ORDERS.md](SYSTEM_TIER_WORK_ORDERS.md), [GROUP_POLICY.md](GROUP_POLICY.md) and
  [E1_PRODUCTION_PLAN.md](E1_PRODUCTION_PLAN.md) for the work itself;
- [SESSION0_CROSS_SERVER.md](SESSION0_CROSS_SERVER.md) (objects across servers: X0, X1, X3, X4 and X5 all shipped),
  [SESSION0_USER_LAUNCH.md](SESSION0_USER_LAUNCH.md) and [SESSION0_LAUNCH_CAPABILITY.md](SESSION0_LAUNCH_CAPABILITY.md)
  (a service starting a process in a user's session: B216 and B241, batch 1174);
- [KNOWN_BUGS.md](KNOWN_BUGS.md) for what is open.

## What the 2026-11-13 list became

| Then | Now |
|---|---|
| 1-3. Wine 5ec3c009 (run dialog merge), 0e5f4da1 (`LookupAccountSid`), 2ebf65d5 (Volatile Environment) to `development` and pinned | Done: all three are in every batch since (checked against batch 1228's Wine 188f33dc) |
| Test hooks behind `WEX_E1_TEST_HOOKS` (7e7a02a2) | On `master` |
| 4. The user name fix on an installed image | Not rechecked here; the batch chain runs installed images in both modes |
| 5. The rest of the hook separation | [E1_PRODUCTION_PLAN.md](E1_PRODUCTION_PLAN.md), "Progress" |
| 6. Display resolution, installing a program, a second user's first logon under enforcement | Not yet looked at |

## Decisions waiting for the owner

- The PAM stack, lockout defaults and unlock, the audit record, the built-in Administrator, and lifting the
  "DO NOT ENABLE" gate ([E1_PRODUCTION_PLAN.md](E1_PRODUCTION_PLAN.md), "Decisions that are the owner's").

The machines and disks the old version listed (wexbuild's `/root/WE-s0` ISO clone and installed disks, Debian's lab
domain) may have been pruned since; check before relying on them.
