#!/usr/bin/env python3
# SPDX-License-Identifier: GPL-2.0-or-later
# Copyright 2026 WineExplorer contributors
"""List known-bug fixes on branches that are not in a given batch."""

import argparse
import os
from pathlib import Path
import re
import subprocess
import sys
from typing import NamedTuple

# python3 -I ignores the script directory: kbcheck is next to this script
sys.path.insert(0, os.path.dirname(os.path.realpath(__file__)))
import kbcheck  # noqa: E402


BRANCH = re.compile(r"(?<![A-Za-z0-9._/-])((?:claude|wex)/[A-Za-z0-9][A-Za-z0-9._/-]*)")
PATH_EXT = re.compile(
    r"\.(?:cs|cpp|cc|c|h|hpp|py|sh|ps1|md|txt|props|xml|json|reg|inf|xaml|csproj|sln)\Z",
    re.IGNORECASE,
)
HEX_VALUE = r"[0-9a-f]{7,40}"
BACKTICK_HASH = re.compile(r"`(" + HEX_VALUE + r")`")
AFTER_BRANCH_HASH = re.compile(
    r"(?:`?"
    + r"(?<![A-Za-z0-9._/-])((?:claude|wex)/[A-Za-z0-9][A-Za-z0-9._/-]*)"
    + r"`?)"
    + r"(?:"
    + r"\s+(?:(?:head|commit|at|pin|on)\s+)?`?(" + HEX_VALUE + r")\b"
    + r"|\s*\(\s*(?:(?:Wine|WE|WineExplorer|wexcomp|vintner|Uno(?:\.UI)?|XamlShim)\s+)?"
    + r"(?:(?:head|commit|at|pin|on)\s+)?`?(" + HEX_VALUE + r")\b"
    + r")"
)
DATE_LIKE = re.compile(r"20\d{2}(?:0[1-9]|1[0-2])(?:0[1-9]|[12]\d|3[01])\Z")

TRAILING_PUNCT = ".,;:)]}'\"`"

SHIPPED_START = re.compile(
    r"^\s*\*{0,2}(?:"
    r"(?:fixed|fix|shipped|on wine development)\b"
    r"|batch\s+\d+[a-z]?\s+shipped\b"
    r")",
    re.IGNORECASE,
)
SHIPPED_MARKER = re.compile(
    r"(?:\bshipped\s+in\s+batch\s+\d+[a-z]?\b"
    r"|\bbatch\s+\d+[a-z]?\s+shipped\b"
    r"|\bon\s+wine\s+development\b"
    r"|\bfixed\s+in\s+batch\s+\d+[a-z]?\b"
    r"|\bfixed,\s*merged\b"
    r"|\bmerged\s+in\s+batch\s+\d+[a-z]?\b)",
    re.IGNORECASE,
)
HISTORY_SPLIT = re.compile(
    r"(?:^|[.;]\s+|\s+)(?:was|before|earlier\s+status|earlier\s+notes?|history)\s*:",
    re.IGNORECASE,
)
UNSHIPPED_MARKER = re.compile(
    r"(?:\bnot\s+shipped\b"
    r"|\bunshipped\b"
    r"|\bnot\s+yet\s+(?:shipped|merged|in\s+a\s+batch)\b"
    r"|\bbatch\s+to\s+come\b"
    r"|\bnext\s+(?:merge|batch)\b"
    r"|\bplanned:\s*batch\b"
    r"|\bpending\s+(?:review\s+and\s+)?batch\b"
    r"|\blands\s+on\b)",
    re.IGNORECASE,
)

OTHER_PROJECT_HINT = re.compile(
    r"\b(XamlShim|Uno\.UI|Uno|wexcomp|vintner)\b",
    re.IGNORECASE,
)
WINE_HINT = re.compile(r"\bWine\b", re.IGNORECASE)
WE_HINT = re.compile(r"\b(?:WineExplorer|WE)\b")


class GitError(Exception):
    """Raised when git cannot inspect the requested repository or revision."""


class Ref(NamedTuple):
    branch: str
    commit: str
    project: str  # "", "wine", "we", or display name of another repository
    other: bool


class Finding(NamedTuple):
    row_id: str
    branch: str
    short_hash: str
    date: str
    status: str
    note: str
    is_other: bool
    is_unresolved: bool = False
    is_miss: bool = False


class Accepted(NamedTuple):
    line_no: int
    row_id: str
    ref: str
    tip: str
    reason: str


ACCEPTED_LINE = re.compile(r"^(\S+)\s+(\S+)(?:\s+tip=([0-9a-fA-F]{7,40}))?\s+(.+)$")


class ParseResult(NamedTuple):
    rows: list
    unreadable: list


PROJECT_DISPLAY = {
    "xamlshim": "XamlShim",
    "uno.ui": "Uno.UI",
    "uno": "Uno",
    "wexcomp": "wexcomp",
    "vintner": "vintner",
}


def normalize_project(label):
    return PROJECT_DISPLAY.get(label.lower(), label)


def is_file_path(branch):
    return branch.startswith("wex/XamlShim/") or bool(PATH_EXT.search(branch))


def strip_branch(name):
    return name.rstrip(TRAILING_PUNCT)


def run_git(git_dir, args, cwd=None):
    """Run git read-only and return CompletedProcess; never invoke a shell."""
    cmd = ["git"]
    if git_dir is not None:
        cmd.append(f"--git-dir={git_dir}")
    cmd.extend(args)
    try:
        return subprocess.run(
            cmd, cwd=cwd, capture_output=True, text=True,
            encoding="utf-8", errors="replace", check=False,
        )
    except OSError as exc:
        raise GitError(f"cannot run git: {exc}") from exc


def resolve_repos(cwd, we_rev, wine_rev_arg, wine_git_arg):
    """Resolve WE repo, WE revision, Wine git dir, and Wine revision."""
    res = run_git(None, ["rev-parse", "--git-common-dir"], cwd=cwd)
    if res.returncode != 0:
        msg = res.stderr.strip() or "not a git repository"
        raise GitError(f"WineExplorer repository: {msg}")
    common_raw = res.stdout.strip()
    common_dir = (Path(cwd) / common_raw).resolve()

    res_we = run_git(None, ["rev-parse", "--git-dir"], cwd=cwd)
    if res_we.returncode != 0:
        msg = res_we.stderr.strip() or "cannot locate git directory"
        raise GitError(f"WineExplorer repository: {msg}")
    we_git = (Path(cwd) / res_we.stdout.strip()).resolve()

    res_rev = run_git(we_git, ["rev-parse", "--verify", f"{we_rev}^{{commit}}"])
    if res_rev.returncode != 0:
        msg = res_rev.stderr.strip() or f"unknown revision {we_rev}"
        raise GitError(f"WineExplorer revision {we_rev!r}: {msg}")
    we_commit = res_rev.stdout.strip()

    if wine_git_arg is not None:
        wine_git = Path(wine_git_arg).resolve()
    else:
        wine_git = common_dir / "modules" / "wine"
    if not wine_git.is_dir():
        raise GitError(f"Wine git directory not found: {wine_git}")
    res_wg = run_git(wine_git, ["rev-parse", "--git-dir"])
    if res_wg.returncode != 0:
        msg = res_wg.stderr.strip() or "not a git repository"
        raise GitError(f"Wine git directory {wine_git}: {msg}")

    if wine_rev_arg is not None:
        wine_target = wine_rev_arg
    else:
        res_link = run_git(we_git, ["ls-tree", we_commit, "--", "wine"])
        if res_link.returncode != 0:
            msg = res_link.stderr.strip() or "ls-tree failed"
            raise GitError(f"reading wine gitlink of {we_rev!r}: {msg}")
        parts = res_link.stdout.strip().split()
        if len(parts) < 4 or parts[0] != "160000" or parts[1] != "commit":
            raise GitError(f"no wine gitlink found at {we_rev!r}")
        wine_target = parts[2]

    res_wr = run_git(wine_git, ["rev-parse", "--verify", f"{wine_target}^{{commit}}"])
    if res_wr.returncode != 0:
        msg = res_wr.stderr.strip() or f"unknown revision {wine_target}"
        raise GitError(f"Wine revision {wine_target!r}: {msg}")
    wine_commit = res_wr.stdout.strip()

    extra_repos = {}
    missing_submodules = []
    for sub in ("wexcomp", "vintner"):
        sub_git = common_dir / "modules" / sub
        if not sub_git.is_dir():
            missing_submodules.append(sub)
            continue
        res_sg = run_git(sub_git, ["rev-parse", "--git-dir"])
        if res_sg.returncode != 0:
            missing_submodules.append(sub)
            continue
        res_sl = run_git(we_git, ["ls-tree", we_commit, "--", sub])
        if res_sl.returncode != 0:
            missing_submodules.append(sub)
            continue
        parts = res_sl.stdout.strip().split()
        if len(parts) < 4 or parts[0] != "160000" or parts[1] != "commit":
            missing_submodules.append(sub)
            continue
        sub_target = parts[2]
        res_sr = run_git(sub_git, ["rev-parse", "--verify", f"{sub_target}^{{commit}}"])
        if res_sr.returncode != 0:
            missing_submodules.append(sub)
            continue
        extra_repos[sub] = (sub_git.resolve(), res_sr.stdout.strip(), f"in {sub}")

    return we_git, we_commit, wine_git, wine_commit, extra_repos, missing_submodules


def parse_bug_rows(text):
    """Parse bug-table rows via kbcheck helpers; report odd rows without crashing."""
    lines = text.splitlines()
    rows = []
    unreadable = []
    active = None
    i = 0
    while i < len(lines):
        line = lines[i]
        try:
            row = kbcheck.cells(line)
        except Exception as exc:  # pragma: no cover - defensive guard
            if active == "bug":
                unreadable.append((i + 1, f"cannot parse row: {exc}"))
            i += 1
            continue
        header = kbcheck.HEADERS.get(tuple(row)) if row is not None else None
        if header:
            active = header
            i += 1
            continue
        if active and not line.strip():
            end = i + 1
            while end < len(lines) and not lines[end].strip():
                end += 1
            following = kbcheck.cells(lines[end]) if end < len(lines) else None
            next_header = kbcheck.HEADERS.get(tuple(following)) if following is not None else None
            if next_header == "bug":
                active = "bug"
                i = end + 1
                continue
            active = None
            i = end
            continue
        if active == "bug" and row is not None:
            if not kbcheck.is_separator(row):
                if len(row) != 4:
                    unreadable.append((i + 1, f"expected 4 cells, got {len(row)}"))
                elif not row[0] or not kbcheck.ID.fullmatch(row[0]):
                    unreadable.append((i + 1, f"invalid bug id {row[0]!r}"))
                else:
                    rows.append((i + 1, row[0], row[3]))
        elif active and row is None:
            active = None
        i += 1
    return ParseResult(rows, unreadable)


def clearly_shipped(state):
    """Return True only when the row clearly states everything named was shipped."""
    stripped = state.strip()
    if not SHIPPED_START.match(stripped):
        return False
    lead_match = HISTORY_SPLIT.search(stripped)
    lead = stripped[:lead_match.start()] if lead_match else stripped
    if not SHIPPED_MARKER.search(lead[:200]):
        return False
    if UNSHIPPED_MARKER.search(lead):
        return False
    return True


def local_clause_before(text, start):
    """Return the local text immediately preceding start within the same clause."""
    window = text[max(0, start - 60):start]
    # Cut at clear clause boundaries so hints from another sentence do not leak in.
    for sep in (";", ". ", "\n"):
        pos = window.rfind(sep)
        if pos != -1:
            window = window[pos + len(sep):]
    return window


def detect_project(text, span_start, span_end, token_text):
    """Identify repository hint immediately around a branch or hash token."""
    project, other = _project_hint(text, span_start, span_end)
    # wex/ branches exist in the Uno and XamlShim repositories only
    if "wex/" in token_text and not other:
        return "Uno or XamlShim", True
    return project, other


def _project_hint(text, span_start, span_end):
    """The project label around a token, or an empty string."""
    before = local_clause_before(text, span_start)
    # Remove any branch/path literals containing hyphens or slashes so names like
    # claude/vintner-boot-integration do not trigger a vintner hint.
    cleaned_before = re.sub(r"`[^`]*`", " ", before)
    cleaned_before = re.sub(r"\b(?:claude|wex)/[A-Za-z0-9._/-]+", " ", cleaned_before)

    # Check the closest explicit project label before the token.
    matches = []
    for match in OTHER_PROJECT_HINT.finditer(cleaned_before):
        matches.append((match.end(), match.group(1), True))
    for match in WINE_HINT.finditer(cleaned_before):
        matches.append((match.end(), "wine", False))
    for match in WE_HINT.finditer(cleaned_before):
        matches.append((match.end(), "we", False))
    if matches:
        matches.sort(key=lambda item: item[0])
        _, label, is_other = matches[-1]
        return (normalize_project(label) if is_other else label), is_other

    # Also check an immediate parenthesized label right after the token, e.g.
    # `claude/uisettings-palette` (Wine b89730f9)
    after = text[span_end:span_end + 32]
    paren = re.match(
        r"`?\s*\(\s*(Wine|WineExplorer|WE|XamlShim|Uno\.UI|Uno|wexcomp|vintner)\b",
        after,
    )
    if paren:
        label = paren.group(1)
        if label.lower() == "wine":
            return "wine", False
        if label in ("WE", "WineExplorer"):
            return "we", False
        return normalize_project(label), True

    # No explicit hint in the immediate clause.
    return "", False


def extract_refs(state):
    """Collect deduplicated (branch, commit, project, other) references from a State cell."""
    refs = []
    covered_branch_spans = []
    covered_hash_spans = []

    def overlaps(span, spans):
        return any(span[0] < s[1] and span[1] > s[0] for s in spans)

    # 1. Branch immediately followed by a commit hash.
    for match in AFTER_BRANCH_HASH.finditer(state):
        raw_branch = match.group(1)
        commit = match.group(2) or match.group(3)
        branch = strip_branch(raw_branch)
        if is_file_path(branch):
            continue
        if DATE_LIKE.fullmatch(commit):
            continue
        project, is_other = detect_project(state, match.start(), match.end(), match.group(0))
        b_start = match.start(1)
        b_end = b_start + len(branch)
        h_group = 2 if match.group(2) else 3
        covered_branch_spans.append((b_start, b_end))
        covered_hash_spans.append(match.span(h_group))
        refs.append(Ref(branch, commit, project, is_other))

    # 2. Branches without a paired hash right after them.
    branches_with_hash = {r.branch for r in refs if r.commit}
    for match in BRANCH.finditer(state):
        branch = strip_branch(match.group(1))
        if not branch or is_file_path(branch):
            continue
        span = (match.start(1), match.start(1) + len(branch))
        if overlaps(span, covered_branch_spans):
            continue
        if branch in branches_with_hash:
            covered_branch_spans.append(span)
            continue
        project, is_other = detect_project(state, span[0], span[1], branch)
        covered_branch_spans.append(span)
        refs.append(Ref(branch, "", project, is_other))

    # 3. Standalone commit hashes in backticks.
    for match in BACKTICK_HASH.finditer(state):
        commit = match.group(1)
        if DATE_LIKE.fullmatch(commit):
            continue
        if overlaps(match.span(1), covered_hash_spans):
            continue
        project, is_other = detect_project(state, match.start(), match.end(), commit)
        covered_hash_spans.append(match.span(1))
        refs.append(Ref("", commit, project, is_other))

    # Deduplicate preserving order.
    deduped = []
    seen = set()
    for ref in refs:
        key = (ref.branch, ref.commit, ref.project, ref.other)
        if key not in seen:
            seen.add(key)
            deduped.append(ref)
    return deduped


def load_refs(git_dir):
    """Map ref names to full commit SHAs using one git for-each-ref call."""
    res = run_git(git_dir, ["for-each-ref", "--format=%(refname) %(objectname)"])
    if res.returncode != 0:
        return {}
    refs = {}
    for line in res.stdout.splitlines():
        parts = line.split()
        if len(parts) == 2:
            refs[parts[0]] = parts[1]
    return refs


def branch_tips(branch, known_refs):
    """Return distinct (refname, sha) tips from refs/heads and refs/remotes/origin."""
    local_ref = f"refs/heads/{branch}"
    remote_ref = f"refs/remotes/origin/{branch}"
    local_sha = known_refs.get(local_ref)
    remote_sha = known_refs.get(remote_ref)
    if local_sha and remote_sha:
        if local_sha == remote_sha:
            return [(local_ref, local_sha)]
        return [(local_ref, local_sha), (remote_ref, remote_sha)]
    if local_sha:
        return [(local_ref, local_sha)]
    if remote_sha:
        return [(remote_ref, remote_sha)]
    return []


def resolve_commit(git_dir, ref, known_refs):
    """Resolve a commit hash or branch name in git_dir; return list of (refname, sha)."""
    if ref.commit:
        res = run_git(git_dir, ["rev-parse", "--verify", f"{ref.commit}^{{commit}}"])
        if res.returncode == 0:
            return [(None, res.stdout.strip())]
        return []
    return branch_tips(ref.branch, known_refs)


def commit_date(git_dir, commit):
    """Return YYYY-MM-DD committer date for commit."""
    res = run_git(git_dir, ["show", "-s", "--format=%cs", commit])
    if res.returncode == 0:
        return res.stdout.strip() or "-"
    return "-"


def is_ancestor(git_dir, commit, target):
    """Return True if commit is an ancestor of target in git_dir."""
    res = run_git(git_dir, ["merge-base", "--is-ancestor", commit, target])
    if res.returncode == 0:
        return True
    if res.returncode == 1:
        return False
    msg = res.stderr.strip() or f"merge-base exited {res.returncode}"
    raise GitError(msg)


def cherry_summary(git_dir, target, commit):
    """Compare patches with git cherry; return (all patches are there, formatted note)."""
    res = run_git(git_dir, ["cherry", target, commit])
    if res.returncode != 0:
        return False, "(git cherry failed)"
    lines = [line for line in res.stdout.splitlines() if line.startswith(("+ ", "- "))]
    equal = sum(1 for line in lines if line.startswith("- "))
    total = len(lines)
    return 0 < equal == total, f"({equal} of {total} commits have an equal patch there)"


def rev_list_count(git_dir, tip, named, target):
    """Count commits reachable from tip that are not in named or target."""
    res = run_git(git_dir, ["rev-list", "--count", tip, f"^{named}", f"^{target}"])
    if res.returncode != 0:
        msg = res.stderr.strip() or f"rev-list exited {res.returncode}"
        raise GitError(msg)
    try:
        return int(res.stdout.strip())
    except ValueError as exc:
        raise GitError(f"bad rev-list count {res.stdout.strip()!r}") from exc


def extra_branch_notes(git_dir, target, named_full, branch, known_refs, commit_cache, named_is_in):
    """Return notes for branch tips that have commits beyond named_full not in target."""
    tips = branch_tips(branch, known_refs)
    has_split = len(tips) > 1
    notes = []
    for refname, tip_sha in tips:
        if tip_sha == named_full:
            continue
        tip_in, _ = check_commit_in_target(git_dir, tip_sha, target, commit_cache)
        if tip_in:
            continue
        label = f"the branch ({refname})" if has_split else "the branch"
        if is_ancestor(git_dir, named_full, tip_sha):
            count = rev_list_count(git_dir, tip_sha, named_full, target)
            noun, verb = ("commit", "is") if count == 1 else ("commits", "are")
            ref_word = "it" if named_is_in else "the named one"
            notes.append(
                f"{label} has {count} {noun} after {ref_word} that {verb} not in (tip {tip_sha[:8]})"
            )
        else:
            notes.append(
                f"{label} tip {tip_sha[:8]} is not in and does not descend from the named commit"
            )
    return notes


def check_commit_in_target(git_dir, full, target, commit_cache):
    """Return (is_in_target, cherry_note) with caching; raises GitError on failure."""
    key = (str(git_dir), full, target)
    if key in commit_cache:
        return commit_cache[key]
    if is_ancestor(git_dir, full, target):
        result = (True, "")
    else:
        # rebased or cherry-picked as a whole: in, under other commits
        all_there, note = cherry_summary(git_dir, target, full)
        result = (all_there, note)
    commit_cache[key] = result
    return result


def classify_ref(
    row_id, ref, we_git, we_rev, wine_git, wine_rev, commit_cache,
    ref_maps=None, extra_repos=None,
):
    """Classify one extracted reference against WE, Wine, and local submodules."""
    branch_disp = ref.branch or "-"
    short_disp = ref.commit[:8] if ref.commit else "-"
    extra_repos = extra_repos or {}
    ref_maps = ref_maps or {}

    if ref.other:
        sub_key = ref.project.lower()
        if sub_key in extra_repos:
            sub_git, sub_rev, sub_in = extra_repos[sub_key]
            candidates = [(sub_key, sub_key, sub_git, sub_rev, sub_in)]
        else:
            return [Finding(
                row_id, branch_disp, short_disp, "-", "unknown commit",
                f"({ref.project}; other repository)", True, False, False,
            )]
    elif ref.project == "wine":
        candidates = [("wine", "Wine", wine_git, wine_rev, "in Wine")]
    elif ref.project == "we":
        candidates = [("we", "WE", we_git, we_rev, "in WE")]
    else:
        candidates = [
            ("wine", "Wine", wine_git, wine_rev, "in Wine"),
            ("we", "WE", we_git, we_rev, "in WE"),
        ]
        for sub_key in ("wexcomp", "vintner"):
            if sub_key in extra_repos:
                sub_git, sub_rev, sub_in = extra_repos[sub_key]
                candidates.append((sub_key, sub_key, sub_git, sub_rev, sub_in))

    resolved = []
    for key, repo_label, git_dir, target, in_label in candidates:
        known = ref_maps.get(key, {})
        tips = resolve_commit(git_dir, ref, known)
        from_commit = bool(ref.commit)
        if not tips and ref.project == "" and ref.branch and ref.commit:
            # Paired branch with no project word: also check the branch tips in repos
            # where the named hash did not resolve.
            tips = branch_tips(ref.branch, known)
            from_commit = False
        if tips:
            resolved.append((key, repo_label, git_dir, target, in_label, known, tips, from_commit))

    if not resolved:
        if ref.project in ("wine", "wexcomp", "vintner"):
            label = "Wine" if ref.project == "wine" else ref.project
            note = f"(not in local {label} repository; a fetch may be needed)"
        elif ref.project == "we":
            note = "(not in local WineExplorer repository; a fetch may be needed)"
        else:
            note = "(not in local repository; a fetch may be needed)"
        return [Finding(row_id, branch_disp, short_disp, "-", "unknown commit", note, True, True, False)]

    multi_repo = len(resolved) > 1
    findings = []
    for _, repo_label, git_dir, target, in_label, known, tips, from_commit in resolved:
        has_split = len(tips) > 1
        for refname, full in tips:
            short_hash = full[:8]
            notes = []
            if multi_repo:
                notes.append(f"({repo_label})")
            if has_split and refname:
                notes.append(f"({refname})")
            try:
                date = commit_date(git_dir, full)
                is_in, cherry_note = check_commit_in_target(git_dir, full, target, commit_cache)
                if cherry_note:
                    notes.append(cherry_note)
                extra_notes = []
                if ref.branch and from_commit:
                    extra_notes = extra_branch_notes(
                        git_dir, target, full, ref.branch, known, commit_cache, is_in,
                    )
                if extra_notes:
                    if is_in:
                        status = f"{in_label}, but {'; '.join(extra_notes)}"
                    else:
                        notes.extend(extra_notes)
                        status = "NOT IN A BATCH"
                    miss = True
                else:
                    status = in_label if is_in else "NOT IN A BATCH"
                    miss = not is_in
            except GitError as exc:
                notes.append(f"(git error: {exc})")
                findings.append(Finding(
                    row_id, branch_disp, short_hash, "-", "unknown commit",
                    "  ".join(notes), True, True, False,
                ))
                continue
            findings.append(Finding(
                row_id, branch_disp, short_hash, date, status,
                "  ".join(notes), False, False, miss,
            ))
    return findings


def format_finding(finding):
    """Format one finding line."""
    parts = [finding.row_id, finding.branch, finding.short_hash, finding.date, finding.status]
    if finding.note:
        parts.append(finding.note)
    return "  ".join(parts)


def sort_key(finding):
    """Sort oldest commit date first, unknown dates last."""
    unknown_date = 1 if finding.date == "-" else 0
    return (unknown_date, finding.date, finding.row_id, finding.branch, finding.short_hash)


def load_accepted(path):
    """Parse accepted exceptions file: '<row_id> <ref> [tip=<hex>] <reason>'."""
    entries = []
    text = path.read_text(encoding="utf-8")
    for line_no, raw in enumerate(text.splitlines(), 1):
        line = raw.strip()
        if not line or line.startswith("#"):
            continue
        match = ACCEPTED_LINE.match(line)
        if not match:
            raise ValueError(f"{path}:{line_no}: invalid accepted entry: {raw!r}")
        row_id, ref, tip, reason = match.groups()
        entries.append(Accepted(line_no, row_id, ref, (tip or "").lower(), reason.strip()))
    return entries


def finding_matches_accepted(finding, entry):
    """Return True if finding matches entry's row id and branch/hash reference."""
    if finding.row_id != entry.row_id:
        return False
    if finding.branch != "-" and finding.branch == entry.ref:
        return True
    ref_low = entry.ref.lower()
    if finding.short_hash != "-" and (
        finding.short_hash.lower().startswith(ref_low)
        or ref_low.startswith(finding.short_hash.lower())
    ):
        return True
    return False


def tip_matches(cur_hash, expected_tip):
    if not expected_tip:
        return True
    if cur_hash == "-":
        return False
    c = cur_hash.lower()
    e = expected_tip.lower()
    return c.startswith(e) or e.startswith(c)


def apply_accepted(main_findings, shipped_disagree, other_findings, accepted_entries):
    """Filter accepted findings and report stale or tip-moved entries."""
    if not accepted_entries:
        return main_findings, shipped_disagree, other_findings, [], []

    used = set()
    accepted_findings = []
    stale_findings = []

    def filter_group(group, allow_accepted=True):
        kept = []
        for f in group:
            if not allow_accepted:
                kept.append(f)
                continue
            candidates = [
                idx for idx, entry in enumerate(accepted_entries)
                if finding_matches_accepted(f, entry)
            ]
            if not candidates:
                kept.append(f)
                continue
            # Prefer an unused entry whose tip matches (paired branches share row_id and branch).
            exact = [idx for idx in candidates if tip_matches(f.short_hash, accepted_entries[idx].tip)]
            exact_unused = [idx for idx in exact if idx not in used]
            matched_idx = (exact_unused or exact or [idx for idx in candidates if idx not in used] or candidates)[0]
            entry = accepted_entries[matched_idx]
            used.add(matched_idx)
            if not entry.tip and f.short_hash != "-" and f.status == "unknown commit":
                stale_findings.append(Finding(
                    entry.row_id, f.branch, f.short_hash, f.date,
                    "ACCEPTED NOW RESOLVES", f"({entry.reason})",
                    False, False, True,
                ))
                continue
            if entry.tip and not tip_matches(f.short_hash, entry.tip):
                stale_findings.append(Finding(
                    entry.row_id, f.branch, f.short_hash, f.date,
                    "ACCEPTED TIP MOVED", f"(was {entry.tip}; {entry.reason})",
                    False, False, True,
                ))
                continue
            note = f"{f.note}  (accepted: {entry.reason})" if f.note else f"(accepted: {entry.reason})"
            accepted_findings.append(f._replace(note=note))
        return kept

    main_out = []
    main_candidates = []
    for f in main_findings:
        if f.is_miss:
            main_candidates.append(f)
        else:
            main_out.append(f)
    main_out.extend(filter_group(main_candidates))
    disagree_out = filter_group(shipped_disagree)
    other_out = filter_group(other_findings)

    for idx, entry in enumerate(accepted_entries):
        if idx not in used:
            stale_findings.append(Finding(
                entry.row_id, entry.ref, entry.tip or "-", "-",
                "ACCEPTED STALE", f"(matches nothing now; {entry.reason})",
                False, False, True,
            ))

    main_out.sort(key=sort_key)
    disagree_out.sort(key=sort_key)
    other_out.sort(key=sort_key)
    accepted_findings.sort(key=sort_key)
    stale_findings.sort(key=sort_key)
    return main_out, disagree_out, other_out, accepted_findings, stale_findings


def check_bugs(text, we_git, we_rev, wine_git, wine_rev, show_all=False, extra_repos=None):
    """Return (main_findings, shipped_disagree, other_findings, unreadable_rows)."""
    parsed = parse_bug_rows(text)
    commit_cache = {}
    extra_repos = extra_repos or {}
    ref_maps = {"we": load_refs(we_git), "wine": load_refs(wine_git)}
    for sub_key, (sub_git, _, _) in extra_repos.items():
        ref_maps[sub_key] = load_refs(sub_git)
    main_findings = []
    shipped_disagree = []
    other_findings = []
    seen = set()

    for _, row_id, state in parsed.rows:
        is_shipped_row = clearly_shipped(state)
        refs = extract_refs(state)
        for ref in refs:
            for finding in classify_ref(
                row_id, ref, we_git, we_rev, wine_git, wine_rev,
                commit_cache, ref_maps=ref_maps, extra_repos=extra_repos,
            ):
                dedup_key = (
                    finding.row_id, finding.branch, finding.short_hash,
                    finding.status, finding.note, is_shipped_row,
                )
                if dedup_key in seen:
                    continue
                seen.add(dedup_key)
                if finding.is_other:
                    other_findings.append(finding)
                elif finding.is_miss:
                    if is_shipped_row:
                        shipped_disagree.append(finding)
                    else:
                        main_findings.append(finding)
                elif show_all:
                    main_findings.append(finding)

    main_findings.sort(key=sort_key)
    shipped_disagree.sort(key=sort_key)
    other_findings.sort(key=sort_key)
    return main_findings, shipped_disagree, other_findings, parsed.unreadable


def summary_line(
    main_findings, shipped_disagree, other_findings,
    accepted_count=0, stale_count=0, missing_submodules=(),
):
    """Format the final summary line."""
    n_unshipped = sum(1 for f in main_findings if f.is_miss)
    n_disagree_lines = len(shipped_disagree)
    n_disagree_rows = len({f.row_id for f in shipped_disagree})
    n_unresolved = sum(1 for f in other_findings if f.is_unresolved)
    n_other_repo = sum(1 for f in other_findings if not f.is_unresolved)

    if n_disagree_lines == n_disagree_rows:
        disagree = f"{n_disagree_rows} marked shipped disagree"
    else:
        disagree = f"{n_disagree_rows} marked shipped disagree ({n_disagree_lines} refs)"
    extras = []
    if n_other_repo:
        extras.append(f"{n_other_repo} in other repositories")
    if accepted_count:
        extras.append(f"{accepted_count} accepted")
    if stale_count:
        extras.append(f"{stale_count} stale accepted")
    if missing_submodules:
        extras.append(f"{' and '.join(missing_submodules)} not cloned locally")
    suffix = f", {', '.join(extras)}" if extras else ""

    if n_unshipped == 0 and n_disagree_lines == 0 and n_unresolved == 0 and stale_count == 0:
        if not n_other_repo and not accepted_count:
            return (
                "summary: nothing to report (0 not in a batch, 0 marked shipped disagree, "
                f"0 unresolved){suffix}"
            )
        return f"summary: 0 not in a batch, 0 marked shipped disagree, 0 unresolved{suffix}"
    return f"summary: {n_unshipped} not in a batch, {disagree}, {n_unresolved} unresolved{suffix}"


def main(argv=None):
    parser = argparse.ArgumentParser(description=__doc__)
    parser.add_argument(
        "--bugs", type=Path,
        default=Path(__file__).resolve().parent.parent / "docs" / "KNOWN_BUGS.md",
        help="path to KNOWN_BUGS.md",
    )
    parser.add_argument(
        "--we", default="HEAD",
        help="WineExplorer revision to check against (default: HEAD)",
    )
    parser.add_argument(
        "--wine", default=None,
        help="Wine revision to check against (default: wine gitlink of --we)",
    )
    parser.add_argument(
        "--wine-git", type=Path, default=None,
        help="Wine git directory (default: <git-common-dir>/modules/wine)",
    )
    parser.add_argument(
        "--accepted", type=Path, default=None,
        help="path to accepted exceptions file (default: docs/kb-unshipped-accepted.txt)",
    )
    parser.add_argument(
        "--all", action="store_true",
        help="print shipped commits (in WE, in Wine) and accepted entries as well",
    )
    args = parser.parse_args(argv)

    try:
        text = args.bugs.read_text(encoding="utf-8")
    except (OSError, UnicodeError) as exc:
        print(f"{args.bugs}: {exc}", file=sys.stderr)
        return 2

    default_accepted = Path(__file__).resolve().parent.parent / "docs" / "kb-unshipped-accepted.txt"
    accepted_path = args.accepted if args.accepted is not None else default_accepted
    accepted_entries = []
    if args.accepted is not None or accepted_path.is_file():
        try:
            accepted_entries = load_accepted(accepted_path)
        except (OSError, UnicodeError, ValueError) as exc:
            print(f"{accepted_path}: {exc}", file=sys.stderr)
            return 2

    try:
        we_git, we_rev, wine_git, wine_rev, extra_repos, missing_submodules = resolve_repos(
            Path.cwd(), args.we, args.wine, args.wine_git,
        )
        main_findings, shipped_disagree, other_findings, unreadable = check_bugs(
            text, we_git, we_rev, wine_git, wine_rev,
            show_all=args.all, extra_repos=extra_repos,
        )
    except GitError as exc:
        print(f"error: {exc}", file=sys.stderr)
        return 2

    main_findings, shipped_disagree, other_findings, accepted_findings, stale_findings = (
        apply_accepted(main_findings, shipped_disagree, other_findings, accepted_entries)
    )

    for line_no, reason in unreadable:
        print(f"{args.bugs}:{line_no}: unreadable row: {reason}", file=sys.stderr)

    printed_any = False
    for finding in main_findings:
        print(format_finding(finding))
        printed_any = True

    if shipped_disagree:
        if printed_any:
            print()
        print("marked shipped, but not in this batch (text and history disagree; superseded branches are normal here):")
        for finding in shipped_disagree:
            print(format_finding(finding))
        printed_any = True

    if stale_findings:
        if printed_any:
            print()
        print("stale or moved accepted entries:")
        for finding in stale_findings:
            print(format_finding(finding))
        printed_any = True

    if other_findings:
        if printed_any:
            print()
        print("other repositories or not fetched:")
        for finding in other_findings:
            print(format_finding(finding))
        printed_any = True

    if args.all and accepted_findings:
        if printed_any:
            print()
        print("accepted exceptions:")
        for finding in accepted_findings:
            print(format_finding(finding))
        printed_any = True

    print(summary_line(
        main_findings, shipped_disagree, other_findings,
        accepted_count=len(accepted_findings),
        stale_count=len(stale_findings),
        missing_submodules=missing_submodules,
    ))

    has_unshipped = any(f.is_miss for f in main_findings)
    has_disagree = bool(shipped_disagree)
    has_unresolved = any(f.is_unresolved for f in other_findings)
    has_stale = bool(stale_findings)
    return 1 if (has_unshipped or has_disagree or has_unresolved or has_stale) else 0


if __name__ == "__main__":
    sys.exit(main())
