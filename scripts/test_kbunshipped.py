#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""Tests for the unshipped known-bugs fix checker."""

import os
from pathlib import Path
import subprocess
import sys
import tempfile
import unittest
from unittest import mock

# python3 -I ignores the current directory: the module is next to this test
sys.path.insert(0, os.path.dirname(os.path.realpath(__file__)))
import kbunshipped  # noqa: E402


def git(cwd, *args, env=None):
    full_env = os.environ.copy()
    full_env.setdefault("GIT_AUTHOR_NAME", "Test User")
    full_env.setdefault("GIT_AUTHOR_EMAIL", "test@example.com")
    full_env.setdefault("GIT_COMMITTER_NAME", "Test User")
    full_env.setdefault("GIT_COMMITTER_EMAIL", "test@example.com")
    if env:
        full_env.update(env)
    res = subprocess.run(
        ["git", *args], cwd=cwd, env=full_env,
        capture_output=True, text=True, encoding="utf-8", check=False,
    )
    if res.returncode != 0:
        raise RuntimeError(f"git {' '.join(args)} failed in {cwd}:\n{res.stderr}")
    return res.stdout.strip()


def commit_file(repo, filename, content, message, date="2026-12-01T12:00:00Z"):
    path = Path(repo) / filename
    path.parent.mkdir(parents=True, exist_ok=True)
    path.write_text(content, encoding="utf-8")
    git(repo, "add", filename)
    git(
        repo, "commit", "-m", message,
        env={"GIT_AUTHOR_DATE": date, "GIT_COMMITTER_DATE": date},
    )
    return git(repo, "rev-parse", "HEAD")


def document(bugs):
    return (
        "| Tag | Session | Area |\n"
        "|---|---|---|\n"
        "| ABC | test | area |\n"
        "\n"
        "| # | Bug | Reported | State |\n"
        "|---|---|---|---|\n"
        f"{bugs}\n"
    )


def make_repos(base):
    """Create a WE repo, a Wine submodule git dir inside .git/modules/wine, and a gitlink."""
    we = Path(base) / "we"
    we.mkdir()
    git(we, "init", "-b", "main")
    commit_file(we, "README.md", "root\n", "we init", date="2026-12-01T10:00:00Z")

    wine_src = Path(base) / "wine-src"
    wine_src.mkdir()
    git(wine_src, "init", "-b", "main")
    wine_base = commit_file(
        wine_src, "a.c", "base\n", "wine init", date="2026-12-01T09:00:00Z",
    )

    wine_git = we / ".git" / "modules" / "wine"
    wine_git.parent.mkdir(parents=True, exist_ok=True)
    git(base, "clone", "--bare", str(wine_src), str(wine_git))

    # Add gitlink entry named 'wine' in the WE repo without requiring network/submodule add.
    git(we, "update-index", "--add", "--cacheinfo", f"160000,{wine_base},wine")
    git(
        we, "commit", "-m", "pin wine",
        env={"GIT_AUTHOR_DATE": "2026-12-01T11:00:00Z", "GIT_COMMITTER_DATE": "2026-12-01T11:00:00Z"},
    )
    return we, wine_src, wine_git, wine_base


class TestKbunshipped(unittest.TestCase):
    def setUp(self):
        self.tmp = tempfile.TemporaryDirectory()
        self.base = Path(self.tmp.name)
        self.we, self.wine_src, self.wine_git, self.wine_base = make_repos(self.base)

    def tearDown(self):
        self.tmp.cleanup()

    def sync_wine_branch(self, branch, commit):
        git(self.wine_git, "fetch", str(self.wine_src), f"{branch}:refs/heads/{branch}")
        return commit

    def sync_wine_remote(self, branch, commit):
        git(self.wine_git, "fetch", str(self.wine_src), f"{branch}:refs/remotes/origin/{branch}")
        return commit

    def update_wine_pin(self, commit):
        git(self.we, "update-index", "--cacheinfo", f"160000,{commit},wine")
        git(
            self.we, "commit", "-m", f"pin wine {commit[:8]}",
            env={"GIT_AUTHOR_DATE": "2026-12-10T10:00:00Z", "GIT_COMMITTER_DATE": "2026-12-10T10:00:00Z"},
        )

    def run_cli(self, text, *extra_args, cwd=None):
        bugs_path = self.base / "KNOWN_BUGS.md"
        bugs_path.write_text(text, encoding="utf-8")
        args = [sys.executable, "-I", str(Path(kbunshipped.__file__)), "--bugs", str(bugs_path)]
        if "--accepted" not in extra_args:
            empty_accepted = self.base / "empty-accepted.txt"
            if not empty_accepted.exists():
                empty_accepted.write_text("", encoding="utf-8")
            args.extend(["--accepted", str(empty_accepted)])
        args.extend(extra_args)
        return subprocess.run(
            args,
            cwd=cwd or self.we,
            capture_output=True, text=True, encoding="utf-8", check=False,
        )

    def test_shipped_by_ancestry_we_and_wine(self):
        we_fix = commit_file(self.we, "fix.txt", "ok\n", "we fix", date="2026-12-02T10:00:00Z")
        wine_fix = commit_file(self.wine_src, "w.c", "ok\n", "wine fix", date="2026-12-03T10:00:00Z")
        self.sync_wine_branch("main", wine_fix)
        self.update_wine_pin(wine_fix)

        text = document(
            f"| B1 | we bug | me | fixed on WE `claude/we-fix` {we_fix[:8]} |\n"
            f"| B2 | wine bug | me | fixed on Wine `claude/wine-fix` {wine_fix[:8]} |"
        )
        res = self.run_cli(text)
        self.assertEqual(res.returncode, 0, res.stderr + res.stdout)
        self.assertIn(
            "summary: nothing to report (0 not in a batch, 0 marked shipped disagree, 0 unresolved)",
            res.stdout,
        )

        res_all = self.run_cli(text, "--all")
        self.assertEqual(res_all.returncode, 0, res_all.stderr + res_all.stdout)
        self.assertIn(f"B1  claude/we-fix  {we_fix[:8]}  2026-12-02  in WE", res_all.stdout)
        self.assertIn(f"B2  claude/wine-fix  {wine_fix[:8]}  2026-12-03  in Wine", res_all.stdout)

    def test_not_shipped_and_oldest_first(self):
        git(self.wine_src, "checkout", "-b", "claude/newer", self.wine_base)
        newer = commit_file(self.wine_src, "new.c", "new\n", "newer", date="2026-12-08T10:00:00Z")
        self.sync_wine_branch("claude/newer", newer)

        git(self.wine_src, "checkout", "-b", "claude/older", self.wine_base)
        older = commit_file(self.wine_src, "old.c", "old\n", "older", date="2026-12-04T10:00:00Z")
        self.sync_wine_branch("claude/older", older)

        text = document(
            f"| B10 | new | me | fixed on Wine `claude/newer` {newer[:8]} |\n"
            f"| B11 | old | me | fixed on `claude/older` (Wine {older[:8]}) |"
        )
        res = self.run_cli(text)
        self.assertEqual(res.returncode, 1, res.stderr + res.stdout)
        lines = [line for line in res.stdout.splitlines() if line.strip()]
        self.assertEqual(len(lines), 3)
        self.assertIn(
            f"B11  claude/older  {older[:8]}  2026-12-04  NOT IN A BATCH  (0 of 1 commits have an equal patch there)",
            lines[0],
        )
        self.assertIn(
            f"B10  claude/newer  {newer[:8]}  2026-12-08  NOT IN A BATCH  (0 of 1 commits have an equal patch there)",
            lines[1],
        )
        self.assertIn("summary: 2 not in a batch, 0 marked shipped disagree, 0 unresolved", lines[2])

    def test_rebased_with_equal_patch(self):
        git(self.wine_src, "checkout", "-b", "claude/rebased", self.wine_base)
        orig = commit_file(self.wine_src, "patch.c", "line1\n", "patch 1", date="2026-12-05T10:00:00Z")
        self.sync_wine_branch("claude/rebased", orig)

        # Cherry-pick onto main so main has an equal patch with a different commit hash.
        git(self.wine_src, "checkout", "main")
        commit_file(self.wine_src, "other.c", "other\n", "unrelated", date="2026-12-06T10:00:00Z")
        git(self.wine_src, "cherry-pick", orig)
        new_main = git(self.wine_src, "rev-parse", "HEAD")
        self.sync_wine_branch("main", new_main)
        self.update_wine_pin(new_main)

        text = document(f"| B20 | rebased | me | fixed on Wine `claude/rebased` {orig[:8]} |")
        res = self.run_cli(text)
        self.assertEqual(res.returncode, 0, res.stderr)
        self.assertIn(
            "summary: nothing to report (0 not in a batch, 0 marked shipped disagree, 0 unresolved)",
            res.stdout,
        )
        res = self.run_cli(text, "--all")
        self.assertIn(
            f"B20  claude/rebased  {orig[:8]}  2026-12-05  in Wine  (1 of 1 commits have an equal patch there)",
            res.stdout,
        )

    def test_branch_name_without_hash(self):
        git(self.wine_src, "checkout", "-b", "claude/only-branch", self.wine_base)
        tip = commit_file(self.wine_src, "b.c", "b\n", "branch tip", date="2026-12-07T10:00:00Z")
        self.sync_wine_branch("claude/only-branch", tip)

        text = document("| B30 | branch only | me | fixed on Wine `claude/only-branch` (`dlls/foo.c`) |")
        res = self.run_cli(text)
        self.assertEqual(res.returncode, 1, res.stderr + res.stdout)
        self.assertIn(
            f"B30  claude/only-branch  {tip[:8]}  2026-12-07  NOT IN A BATCH  (0 of 1 commits have an equal patch there)",
            res.stdout,
        )

    def test_unknown_hash_and_other_repositories_grouped(self):
        text = document(
            "| B40 | unfetched | me | fixed on `deadbeef` |\n"
            "| B41 | uno | me | fixed on Uno.UI branch wex/uno-fix 1234abcd |\n"
            "| B42 | path | me | fixed on Uno `wex/items` (`wex/XamlShim/NativeLists.cs`) |"
        )
        res = self.run_cli(text)
        self.assertEqual(res.returncode, 1, res.stderr + res.stdout)
        self.assertIn("other repositories or not fetched:", res.stdout)
        self.assertIn("B40  -  deadbeef  -  unknown commit  (not in local repository; a fetch may be needed)", res.stdout)
        self.assertIn("B41  wex/uno-fix  1234abcd  -  unknown commit  (Uno.UI; other repository)", res.stdout)
        self.assertIn("B42  wex/items  -  -  unknown commit  (Uno; other repository)", res.stdout)
        self.assertNotIn("NativeLists.cs", res.stdout)
        self.assertIn("summary: 0 not in a batch, 0 marked shipped disagree, 1 unresolved, 2 in other repositories", res.stdout)

    def test_escaped_pipe_and_unreadable_row(self):
        git(self.wine_src, "checkout", "-b", "claude/pipe-fix", self.wine_base)
        tip = commit_file(self.wine_src, "p.c", "p\n", "pipe fix", date="2026-12-09T10:00:00Z")
        self.sync_wine_branch("claude/pipe-fix", tip)

        text = document(
            rf"| B50 | flag A \| B | me | fixed on Wine `claude/pipe-fix` {tip[:8]} (check A \| B) |" + "\n"
            "| B51 | too few cells | me |\n"
            "| bad | wrong id | me | open |"
        )
        res = self.run_cli(text)
        self.assertEqual(res.returncode, 1, res.stderr + res.stdout)
        self.assertIn(f"B50  claude/pipe-fix  {tip[:8]}  2026-12-09  NOT IN A BATCH", res.stdout)
        self.assertIn("unreadable row: expected 4 cells, got 3", res.stderr)
        self.assertIn("unreadable row: invalid bug id 'bad'", res.stderr)

    def test_worktree_finds_wine_submodule(self):
        git(self.wine_src, "checkout", "-b", "claude/wt-fix", self.wine_base)
        tip = commit_file(self.wine_src, "wt.c", "wt\n", "wt fix", date="2026-12-06T10:00:00Z")
        self.sync_wine_branch("claude/wt-fix", tip)

        wt = self.base / "we-worktree"
        git(self.we, "worktree", "add", "--detach", str(wt), "HEAD")

        text = document(f"| B60 | worktree | me | fixed on Wine `claude/wt-fix` {tip[:8]} |")
        res = self.run_cli(text, cwd=wt)
        self.assertEqual(res.returncode, 1, res.stderr + res.stdout)
        self.assertIn(f"B60  claude/wt-fix  {tip[:8]}  2026-12-06  NOT IN A BATCH", res.stdout)

    def test_shipped_row_skipped_but_followup_kept(self):
        git(self.wine_src, "checkout", "-b", "claude/old-branch", self.wine_base)
        old_tip = commit_file(self.wine_src, "o.c", "o\n", "old", date="2026-12-02T10:00:00Z")
        self.sync_wine_branch("claude/old-branch", old_tip)

        text = document(
            f"| B70 | done | me | **Fixed, shipped in batch 1250** (2026-12-20, Wine `claude/old-branch` {old_tip[:8]}) |\n"
            f"| B71 | partial | me | **Fixed, shipped in batch 1250**. Follow-up on Wine `claude/old-branch` {old_tip[:8]}, not shipped |"
        )
        res = self.run_cli(text)
        self.assertEqual(res.returncode, 1, res.stderr + res.stdout)
        self.assertIn("marked shipped, but not in this batch", res.stdout)
        self.assertIn(f"B70  claude/old-branch  {old_tip[:8]}", res.stdout)
        self.assertIn(f"B71  claude/old-branch  {old_tip[:8]}", res.stdout)
        self.assertIn("summary: 1 not in a batch, 1 marked shipped disagree, 0 unresolved", res.stdout)

    def test_branch_name_containing_vintner_not_misclassified(self):
        we_fix = commit_file(
            self.we, "boot.txt", "boot\n", "boot fix", date="2026-12-02T10:00:00Z",
        )
        text = document(f"| B80 | boot | me | **Fixed** on `claude/vintner-boot-integration` {we_fix[:8]} |")
        res = self.run_cli(text, "--all")
        self.assertEqual(res.returncode, 0, res.stderr + res.stdout)
        self.assertIn(f"B80  claude/vintner-boot-integration  {we_fix[:8]}  2026-12-02  in WE", res.stdout)
        self.assertNotIn("other repository", res.stdout)

    def test_usage_and_git_errors_exit_2(self):
        bad_arg = self.run_cli(document("| B1 | a | b | open |"), "--no-such-flag")
        self.assertEqual(bad_arg.returncode, 2)

        bad_rev = self.run_cli(document("| B1 | a | b | open |"), "--we", "no-such-rev")
        self.assertEqual(bad_rev.returncode, 2)

        not_repo = self.base / "plain"
        not_repo.mkdir()
        no_git = self.run_cli(document("| B1 | a | b | open |"), cwd=not_repo)
        self.assertEqual(no_git.returncode, 2)

    def test_shipped_row_checked_in_disagreement_group(self):
        git(self.wine_src, "checkout", "-b", "claude/shipped-miss", self.wine_base)
        tip = commit_file(self.wine_src, "sm.c", "sm\n", "missed", date="2026-12-03T10:00:00Z")
        self.sync_wine_branch("claude/shipped-miss", tip)

        text = document(
            f"| B90 | done | me | **Fixed, shipped in batch 1250** (2026-12-20, Wine `claude/shipped-miss` {tip[:8]}) |"
        )
        res = self.run_cli(text)
        self.assertEqual(res.returncode, 1, res.stderr + res.stdout)
        self.assertIn("disagree", res.stdout)
        self.assertIn("superseded", res.stdout.lower())
        self.assertIn(f"B90  claude/shipped-miss  {tip[:8]}  2026-12-03  NOT IN A BATCH", res.stdout)
        last_line = res.stdout.strip().splitlines()[-1]
        self.assertIn("summary:", last_line)
        self.assertIn("1 marked shipped disagree", last_line)

    def test_local_branch_does_not_hide_newer_remote(self):
        git(self.wine_src, "checkout", "-b", "claude/split", self.wine_base)
        local_tip = commit_file(self.wine_src, "s1.c", "s1\n", "local", date="2026-12-02T10:00:00Z")
        self.sync_wine_branch("claude/split", local_tip)
        self.update_wine_pin(local_tip)

        remote_tip = commit_file(self.wine_src, "s2.c", "s2\n", "remote", date="2026-12-04T10:00:00Z")
        self.sync_wine_remote("claude/split", remote_tip)

        text = document("| B91 | split | me | fixed on Wine `claude/split` |")
        res = self.run_cli(text)
        self.assertEqual(res.returncode, 1, res.stderr + res.stdout)
        self.assertIn(f"B91  claude/split  {remote_tip[:8]}  2026-12-04  NOT IN A BATCH", res.stdout)
        self.assertIn("refs/remotes/origin/claude/split", res.stdout)

    def test_paired_branch_in_both_repos_checked_both(self):
        git(self.wine_src, "checkout", "-b", "claude/paired", self.wine_base)
        wine_tip = commit_file(self.wine_src, "pw.c", "pw\n", "wine paired", date="2026-12-02T10:00:00Z")
        self.sync_wine_branch("claude/paired", wine_tip)
        self.update_wine_pin(wine_tip)

        we_base = git(self.we, "rev-parse", "HEAD")
        git(self.we, "checkout", "-b", "claude/paired", we_base)
        we_tip = commit_file(self.we, "pe.txt", "pe\n", "we paired", date="2026-12-05T10:00:00Z")
        git(self.we, "checkout", "main")

        text = document("| B92 | paired | me | fixed on `claude/paired` |")
        res = self.run_cli(text)
        self.assertEqual(res.returncode, 1, res.stderr + res.stdout)
        self.assertIn(f"B92  claude/paired  {we_tip[:8]}  2026-12-05  NOT IN A BATCH", res.stdout)
        self.assertIn("WE", res.stdout)

    def test_unresolved_we_or_wine_exits_1_and_summary_printed(self):
        res_clean = self.run_cli(document("| B93 | open | me | open, no branch |"))
        self.assertEqual(res_clean.returncode, 0, res_clean.stderr + res_clean.stdout)
        last_clean = res_clean.stdout.strip().splitlines()[-1]
        self.assertIn("summary:", last_clean)
        self.assertIn("nothing to report", last_clean)

        res_unk = self.run_cli(document("| B94 | unfetched | me | fixed on `deadbeef` |"))
        self.assertEqual(res_unk.returncode, 1, res_unk.stderr + res_unk.stdout)
        last_unk = res_unk.stdout.strip().splitlines()[-1]
        self.assertIn("summary:", last_unk)
        self.assertIn("1 unresolved", last_unk)

        res_other = self.run_cli(document("| B95 | uno | me | fixed on Uno.UI branch wex/uno-x 1234abcd |"))
        self.assertEqual(res_other.returncode, 0, res_other.stderr + res_other.stdout)
        last_other = res_other.stdout.strip().splitlines()[-1]
        self.assertIn("0 unresolved", last_other)
        self.assertIn("1 in other repositories", last_other)

    def test_branch_with_commits_after_named_hash(self):
        git(self.wine_src, "checkout", "-b", "claude/extra", self.wine_base)
        named = commit_file(self.wine_src, "e1.c", "e1\n", "named", date="2026-12-02T10:00:00Z")
        self.update_wine_pin(named)
        commit_file(self.wine_src, "e2.c", "e2\n", "extra 1", date="2026-12-03T10:00:00Z")
        tip = commit_file(self.wine_src, "e3.c", "e3\n", "extra 2", date="2026-12-04T10:00:00Z")
        self.sync_wine_branch("claude/extra", tip)

        text = document(f"| B96 | extra | me | fixed on Wine `claude/extra` {named[:8]} |")
        res = self.run_cli(text)
        self.assertEqual(res.returncode, 1, res.stderr + res.stdout)
        self.assertIn("in Wine, but the branch has 2 commits after it that are not in", res.stdout)
        self.assertIn(tip[:8], res.stdout)

    def test_git_error_in_ancestry_does_not_abort_run(self):
        git(self.wine_src, "checkout", "-b", "claude/err-a", self.wine_base)
        commit_a = commit_file(self.wine_src, "ea.c", "ea\n", "err a", date="2026-12-02T10:00:00Z")
        self.sync_wine_branch("claude/err-a", commit_a)

        git(self.wine_src, "checkout", "-b", "claude/ok-b", self.wine_base)
        commit_b = commit_file(self.wine_src, "eb.c", "eb\n", "ok b", date="2026-12-03T10:00:00Z")
        self.sync_wine_branch("claude/ok-b", commit_b)

        text = document(
            f"| B97 | err | me | fixed on Wine `claude/err-a` {commit_a[:8]} |\n"
            f"| B98 | ok | me | fixed on Wine `claude/ok-b` {commit_b[:8]} |"
        )
        real_run_git = kbunshipped.run_git

        def failing_run_git(git_dir, args, cwd=None):
            if args[:2] == ["merge-base", "--is-ancestor"] and commit_a in args:
                return subprocess.CompletedProcess(
                    ["git", *args], 128, "", "simulated corrupt commit graph",
                )
            return real_run_git(git_dir, args, cwd=cwd)

        with mock.patch.object(kbunshipped, "run_git", side_effect=failing_run_git):
            groups = kbunshipped.check_bugs(
                text, self.we / ".git", git(self.we, "rev-parse", "HEAD"),
                self.wine_git, self.wine_base,
            )
        main_findings, _, other_findings, _ = groups
        self.assertEqual(len(main_findings), 1)
        self.assertEqual(main_findings[0].row_id, "B98")
        self.assertEqual(main_findings[0].status, "NOT IN A BATCH")
        self.assertEqual(len(other_findings), 1)
        self.assertEqual(other_findings[0].row_id, "B97")
        self.assertEqual(other_findings[0].status, "unknown commit")
        self.assertIn("simulated corrupt commit graph", other_findings[0].note)

    def test_accepted_file_suppresses_and_detects_stale_and_moved(self):
        git(self.wine_src, "checkout", "-b", "claude/acc-ok", self.wine_base)
        ok_tip = commit_file(self.wine_src, "ao.c", "ao\n", "acc ok", date="2026-12-02T10:00:00Z")
        self.sync_wine_branch("claude/acc-ok", ok_tip)

        git(self.wine_src, "checkout", "-b", "claude/acc-moved", self.wine_base)
        old_tip = commit_file(self.wine_src, "am1.c", "am1\n", "moved 1", date="2026-12-02T10:00:00Z")
        new_tip = commit_file(self.wine_src, "am2.c", "am2\n", "moved 2", date="2026-12-03T10:00:00Z")
        self.sync_wine_branch("claude/acc-moved", new_tip)

        accepted = self.base / "accepted.txt"
        accepted.write_text(
            "# comment line\n"
            f"B101 claude/acc-ok tip={ok_tip[:8]} superseded by something else\n"
            f"B102 claude/acc-moved tip={old_tip[:8]} old superseded tip\n"
            "B103 claude/gone tip=12345678 no longer listed\n",
            encoding="utf-8",
        )
        # First check only the clean accepted entry: exit 0, hidden by default, shown with --all.
        accepted_clean = self.base / "accepted_clean.txt"
        accepted_clean.write_text(
            f"B101 claude/acc-ok tip={ok_tip[:8]} superseded by something else\n",
            encoding="utf-8",
        )
        text_clean = document(f"| B101 | ok | me | fixed on Wine `claude/acc-ok` {ok_tip[:8]} |")
        res_clean = self.run_cli(text_clean, "--accepted", str(accepted_clean))
        self.assertEqual(res_clean.returncode, 0, res_clean.stderr + res_clean.stdout)
        self.assertNotIn("B101", res_clean.stdout)
        self.assertIn("1 accepted", res_clean.stdout)

        res_all = self.run_cli(text_clean, "--accepted", str(accepted_clean), "--all")
        self.assertEqual(res_all.returncode, 0, res_all.stderr + res_all.stdout)
        self.assertIn("B101", res_all.stdout)
        self.assertIn("superseded by something else", res_all.stdout)

        # Now check moved and stale entries: both must be reported and exit 1.
        text_bad = document(
            f"| B101 | ok | me | fixed on Wine `claude/acc-ok` {ok_tip[:8]} |\n"
            f"| B102 | moved | me | fixed on Wine `claude/acc-moved` |"
        )
        res_bad = self.run_cli(text_bad, "--accepted", str(accepted))
        self.assertEqual(res_bad.returncode, 1, res_bad.stderr + res_bad.stdout)
        self.assertIn("B102", res_bad.stdout)
        self.assertIn("B103", res_bad.stdout)
        self.assertIn("1 accepted", res_bad.stdout)

    def test_branch_with_hash_checks_paired_branch_in_other_repo(self):
        git(self.wine_src, "checkout", "-b", "claude/pair-hash", self.wine_base)
        wine_tip = commit_file(self.wine_src, "ph.c", "ph\n", "wine pair hash", date="2026-12-02T10:00:00Z")
        self.sync_wine_branch("claude/pair-hash", wine_tip)
        self.update_wine_pin(wine_tip)

        we_base = git(self.we, "rev-parse", "HEAD")
        git(self.we, "checkout", "-b", "claude/pair-hash", we_base)
        we_tip = commit_file(self.we, "ph.txt", "ph\n", "we pair hash", date="2026-12-04T10:00:00Z")
        git(self.we, "checkout", "main")

        text = document(f"| B110 | paired hash | me | fixed on `claude/pair-hash` {wine_tip[:8]} |")
        res = self.run_cli(text)
        self.assertEqual(res.returncode, 1, res.stderr + res.stdout)
        self.assertIn(f"B110  claude/pair-hash  {we_tip[:8]}  2026-12-04  NOT IN A BATCH", res.stdout)
        self.assertIn("WE", res.stdout)

    def test_named_commit_in_but_branch_ahead_wording(self):
        git(self.wine_src, "checkout", "-b", "claude/ahead", self.wine_base)
        named = commit_file(self.wine_src, "a1.c", "a1\n", "named", date="2026-12-02T10:00:00Z")
        self.update_wine_pin(named)
        commit_file(self.wine_src, "a2.c", "a2\n", "extra 1", date="2026-12-03T10:00:00Z")
        tip = commit_file(self.wine_src, "a3.c", "a3\n", "extra 2", date="2026-12-04T10:00:00Z")
        self.sync_wine_branch("claude/ahead", tip)

        text = document(f"| B111 | ahead | me | fixed on Wine `claude/ahead` {named[:8]} |")
        res = self.run_cli(text)
        self.assertEqual(res.returncode, 1, res.stderr + res.stdout)
        self.assertIn("in Wine, but the branch has 2 commits after it that are not in", res.stdout)
        self.assertNotIn("NOT IN A BATCH", res.stdout)

    def test_wexcomp_and_vintner_submodules_checked_when_present(self):
        wc_src = self.base / "wexcomp-src"
        wc_src.mkdir()
        git(wc_src, "init", "-b", "main")
        wc_base = commit_file(wc_src, "c.c", "base\n", "wc init", date="2026-12-01T09:00:00Z")
        wc_git = self.we / ".git" / "modules" / "wexcomp"
        wc_git.parent.mkdir(parents=True, exist_ok=True)
        git(self.base, "clone", "--bare", str(wc_src), str(wc_git))
        git(self.we, "update-index", "--add", "--cacheinfo", f"160000,{wc_base},wexcomp")
        git(
            self.we, "commit", "-m", "pin wexcomp",
            env={"GIT_AUTHOR_DATE": "2026-12-01T11:30:00Z", "GIT_COMMITTER_DATE": "2026-12-01T11:30:00Z"},
        )

        git(wc_src, "checkout", "-b", "claude/wc-fix", wc_base)
        wc_tip = commit_file(wc_src, "fix.c", "fix\n", "wc fix", date="2026-12-06T10:00:00Z")
        git(wc_git, "fetch", str(wc_src), "claude/wc-fix:refs/heads/claude/wc-fix")

        # wexcomp exists locally (unshipped commit found); vintner does not (grouped + noted in summary).
        text = document(
            f"| B112 | wc | me | fixed on wexcomp `claude/wc-fix` {wc_tip[:8]} |\n"
            "| B113 | vn | me | fixed on vintner `claude/vn-fix` |"
        )
        res = self.run_cli(text)
        self.assertEqual(res.returncode, 1, res.stderr + res.stdout)
        self.assertIn(f"B112  claude/wc-fix  {wc_tip[:8]}  2026-12-06  NOT IN A BATCH", res.stdout)
        self.assertIn("B113  claude/vn-fix  -  -  unknown commit  (vintner; other repository)", res.stdout)
        self.assertIn("vintner not cloned locally", res.stdout)


if __name__ == "__main__":
    unittest.main()
