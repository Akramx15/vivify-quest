#!/usr/bin/env python3
"""Release notes for a Vivify release (build.yml, job `release`).

Two uses:
  release-notes.py changes  --to REF [--tag TAG]
      Prints the commits since the previous v* tag, the text the Copilot
      summary is written from.
  release-notes.py notes    --to REF --tag TAG --version V --source S
                            --files DIR [--summary FILE] [--out FILE]
      Writes the release body: the Copilot summary (when FILE has one), the
      downloads with what each file is for, new contributors, everyone who
      contributed, and the commits.

Contributors come from git (authors and Co-authored-by trailers) between the
previous v* tag and REF. GitHub logins are looked up with `gh api` (GH_TOKEN),
so the names link to profiles and someone who committed under two emails is
counted once. Without the API the names and emails from git are used.
"""
import argparse
import json
import os
import re
import subprocess
import sys
from pathlib import Path

REPO = os.environ.get("GITHUB_REPOSITORY", "")
SERVER = os.environ.get("GITHUB_SERVER_URL", "https://github.com")

# Bots and AI assistants: their commits stay in the list of changes, but they
# are not listed as contributors.
BOT_LOGINS = {"copilot", "claude", "github-actions", "dependabot", "web-flow"}
BOT_EMAILS = {"noreply@anthropic.com", "noreply@github.com"}

NOREPLY = re.compile(r"^(?:\d+\+)?([A-Za-z0-9-]+)@users\.noreply\.github\.com$")


def git(*args, check=True):
    out = subprocess.run(["git", *args], capture_output=True, text=True)
    if check and out.returncode != 0:
        sys.exit(f"git {' '.join(args)} failed: {out.stderr.strip()}")
    return out.stdout.strip() if out.returncode == 0 else ""


def gh_json(path):
    if not REPO or not (os.environ.get("GH_TOKEN") or os.environ.get("GITHUB_TOKEN")):
        return None
    out = subprocess.run(["gh", "api", path], capture_output=True, text=True)
    if out.returncode != 0:
        return None
    try:
        return json.loads(out.stdout)
    except ValueError:
        return None


def previous_tag(to, tag):
    """The newest v* tag before `to`, never `tag` itself."""
    args = ["describe", "--tags", "--abbrev=0", "--match", "v[0-9]*"]
    if tag:
        args += ["--exclude", tag]
    return git(*args, f"{to}^", check=False) or None


def commit_range(to, prev):
    return f"{prev}..{to}" if prev else to


# --- the files ---------------------------------------------------------------

PORTS = {
    "CustomJSONData": "CustomJSONData",
    "Tracks": "Tracks",
    "NoodleExtensions": "Noodle Extensions",
    "Chroma": "Chroma",
}


def describe_file(name):
    """What a release file is for, or None for a file the notes don't know."""
    game = "Beat Saber 1.45.3" if "-bs1.45.3" in name else "Beat Saber 1.40.8"
    if name.startswith("Vivify-Lite-v"):
        return (f"{game}, Lite: the feature set of 0.14.7 plus the geometry-shader "
                "setting. Install this or the full build, not both.")
    if name.startswith("Vivify-v"):
        return f"{game}, full build with every feature."
    if name.startswith("VTR-v"):
        return ("Beat Saber 1.40.8, VTR (Vivify to ReeSabers): turns a Vivify map's "
                "custom saber, trail and notes into ReeSabers presets on the headset. "
                "Needs ReeSabers 0.4 or newer.")
    if name.startswith("Replay4Vivify"):
        return ("Beat Saber 1.40.8, Replay for Vivify: watch and render the replays "
                "Vivify records on the headset (Record Replays in Vivify's settings), "
                "no BeatLeader or ScoreSaber needed. Install it instead of Replay.")
    for key, label in PORTS.items():
        if key.lower() in name.lower().replace(" ", ""):
            return (f"{label} ported to Beat Saber 1.45.3, which Vivify needs there "
                    "and which has no release for that version yet. 1.45.3 only.")
    return None


def file_guide(files_dir):
    files = sorted(p.name for p in Path(files_dir).glob("*.qmod"))
    # 1.40.8 first, then 1.45.3; in each, full, Lite, Replay4Vivify, ports.
    order = lambda n: ("-bs1.45.3" in n or describe_file(n) is not None and "1.45.3 only" in describe_file(n),
                       0 if n.startswith("Vivify-v") else 1 if n.startswith("Vivify-Lite") else
                       2 if n.startswith("Replay4Vivify") else 3 if n.startswith("VTR-v") else 4, n)
    lines = []
    for name in sorted(files, key=order):
        lines.append(f"- **{name}**: {describe_file(name) or 'Part of this release.'}")
    return lines


# --- the people --------------------------------------------------------------


class People:
    def __init__(self):
        self.login_of_email = {}
        self.sha_of_email = {}

    def login(self, email, sha):
        key = email.lower()
        if key in self.login_of_email:
            return self.login_of_email[key]
        login = None
        m = NOREPLY.match(email)
        if m:
            login = m.group(1)
        elif sha:
            data = gh_json(f"repos/{REPO}/commits/{sha}")
            if data and data.get("author"):
                login = data["author"].get("login")
        self.login_of_email[key] = login
        return login


def is_bot(name, email, login):
    email = email.lower()
    return (email in BOT_EMAILS or "[bot]" in (login or "") or "[bot]" in name
            or (login or "").lower() in BOT_LOGINS or email.endswith("[bot]@users.noreply.github.com"))


def contributors(rng):
    """[(key, display, emails, login)] in order of first commit in the range."""
    fmt = "%H%x1f%an%x1f%ae%x1f%(trailers:key=Co-authored-by,valueonly,separator=%x1e)"
    raw = git("log", "--reverse", "--no-merges", f"--format={fmt}%x1d", rng)
    people, seen = People(), {}
    for rec in raw.split("\x1d"):
        rec = rec.strip("\n")
        if not rec:
            continue
        sha, name, email, trailers = (rec.split("\x1f") + [""] * 4)[:4]
        found = [(name, email)]
        for t in filter(None, trailers.split("\x1e")):
            m = re.match(r"\s*(.*?)\s*<([^>]+)>", t)
            if m:
                found.append((m.group(1), m.group(2)))
        for n, e in found:
            login = people.login(e, sha if e == email else None)
            if is_bot(n, e, login):
                continue
            key = (login or e).lower()
            if key not in seen:
                seen[key] = {"display": f"@{login}" if login else n, "emails": set(), "login": login}
            seen[key]["emails"].add(e.lower())
    return seen


def is_new(person, prev):
    """True when nobody under this login or these emails committed before `prev`."""
    if not prev:
        return True
    if person["login"]:
        data = gh_json(f"repos/{REPO}/commits?sha={prev}&author={person['login']}&per_page=1")
        if data:
            return False
    for e in person["emails"]:
        if git("log", "-1", "--format=%H", "-i", "-F", f"--author=<{e}>", prev, check=False):
            return False
        if git("log", "-1", "--format=%H", "-i", "-F", f"--grep=<{e}>", prev, check=False):
            return False
    return True


# --- the commits -------------------------------------------------------------


def changes(rng, limit=60):
    lines = git("log", "--no-merges", "--format=- %s (%h)", rng).splitlines()
    more = len(lines) - limit
    lines = lines[:limit]
    if more > 0:
        lines.append(f"- …and {more} more")
    return lines


def main():
    ap = argparse.ArgumentParser()
    ap.add_argument("mode", choices=["changes", "notes"])
    ap.add_argument("--to", default="HEAD")
    ap.add_argument("--tag", default="")
    ap.add_argument("--version", default="")
    ap.add_argument("--source", default="")
    ap.add_argument("--ref", default="")
    ap.add_argument("--files", default=".")
    ap.add_argument("--summary", default="")
    ap.add_argument("--out", default="-")
    a = ap.parse_args()

    prev = previous_tag(a.to, a.tag)
    rng = commit_range(a.to, prev)

    if a.mode == "changes":
        print(f"Previous release: {prev or '(none)'}")
        print("\n".join(git("log", "--no-merges", "--format=- %s%n%b", rng).splitlines()[:400]))
        return

    body = []
    summary = Path(a.summary).read_text().strip() if a.summary and Path(a.summary).is_file() else ""
    if summary:
        body += ["## Summary", "", summary, "",
                 "<sub>Written by GitHub Copilot from the commits below.</sub>", ""]

    body += [
        "Personal Quest build of Vivify (merge of axo-lotl/Vivifhy-Quest,",
        "rbatteries1-design/Vivify-Quest-Port, and Lars27110/Vivify-Quest —",
        "see README for what was merged from each).",
        "",
        "## Downloads",
        "",
        "Install one Vivify QMOD for your game version; Vivify's in-game updater picks the right one itself.",
        "",
        *file_guide(a.files),
        "",
    ]

    people = contributors(rng)
    new = [p for p in people.values() if is_new(p, prev)]
    if new:
        body += ["## New contributors", ""]
        body += [f"- {p['display']} made their first contribution in this release" for p in new]
        body += [""]
    if people:
        body += ["## Contributors", "", "Thanks to everyone who worked on this release: "
                 + ", ".join(p["display"] for p in people.values()), ""]

    body += ["## What changed", "", *(changes(rng) or ["- (no commits)"]), ""]
    if prev and REPO and a.tag:
        body += [f"**Full changelog**: {SERVER}/{REPO}/compare/{prev}...{a.tag}", ""]
    if a.ref or a.source:
        body += [f"Built from `{a.ref}` (dependency source: {a.source})."]

    text = "\n".join(body).rstrip() + "\n"
    if a.out == "-":
        sys.stdout.write(text)
    else:
        Path(a.out).write_text(text)


if __name__ == "__main__":
    main()
