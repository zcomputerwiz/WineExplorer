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

    def update_wine_pin(self, commit):
        git(self.we, "update-index", "--cacheinfo", f"160000,{commit},wine")
        git(
            self.we, "commit", "-m", f"pin wine {commit[:8]}",
            env={"GIT_AUTHOR_DATE": "2026-12-10T10:00:00Z", "GIT_COMMITTER_DATE": "2026-12-10T10:00:00Z"},
        )

    def run_cli(self, text, *extra_args, cwd=None):
        bugs_path = self.base / "KNOWN_BUGS.md"
        bugs_path.write_text(text, encoding="utf-8")
        return subprocess.run(
            [sys.executable, "-I", str(Path(kbunshipped.__file__)), "--bugs", str(bugs_path), *extra_args],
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
        self.assertEqual(res.stdout.strip(), "")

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
        self.assertEqual(len(lines), 2)
        self.assertIn(
            f"B11  claude/older  {older[:8]}  2026-12-04  NOT IN A BATCH  (0 of 1 commits have an equal patch there)",
            lines[0],
        )
        self.assertIn(
            f"B10  claude/newer  {newer[:8]}  2026-12-08  NOT IN A BATCH  (0 of 1 commits have an equal patch there)",
            lines[1],
        )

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
        self.assertEqual((res.returncode, res.stdout), (0, ""), res.stderr)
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
        self.assertEqual(res.returncode, 0, res.stderr + res.stdout)
        self.assertIn("other repositories or not fetched:", res.stdout)
        self.assertIn("B40  -  deadbeef  -  unknown commit  (not in local repository; a fetch may be needed)", res.stdout)
        self.assertIn("B41  wex/uno-fix  1234abcd  -  unknown commit  (Uno.UI; other repository)", res.stdout)
        self.assertIn("B42  wex/items  -  -  unknown commit  (Uno; other repository)", res.stdout)
        self.assertNotIn("NativeLists.cs", res.stdout)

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
        self.assertNotIn("B70", res.stdout)
        self.assertIn(f"B71  claude/old-branch  {old_tip[:8]}", res.stdout)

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


if __name__ == "__main__":
    unittest.main()
