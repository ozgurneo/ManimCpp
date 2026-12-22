#!/usr/bin/env python3
"""Publishes the current commit of this (private) repository to the public one.

    python3 packaging/publish.py                  # shows what would be published and asks
    python3 packaging/publish.py -m "Version 0.2" # with a message for the public commit
    python3 packaging/publish.py --dry-run        # only shows it

Two repositories: this one is private and has everything; the public one gets a copy of the files without what
packaging/publish-exclude.txt lists (the folder private/, at least). One-time setup, with the public repository's address:

    git remote add public https://github.com/<owner>/<repository>.git

What a publish does: it takes the files of the last commit here (commit first; uncommitted changes are refused), leaves out
the excluded paths, and makes ONE new commit on the public repository's main branch from that. The public repository gets
neither this repository's history nor its commit messages, and no file that was ever only here. On the public repository
that push starts the GitHub workflow, which builds for Windows, macOS and Linux and replaces the .dmg on its Releases page.

Works the same on Windows and macOS; needs only git and Python.
"""
import argparse
import datetime
import os
import subprocess
import sys
import tempfile
from pathlib import Path

ROOT = Path(__file__).resolve().parents[1]
EXCLUDE_FILE = ROOT / "packaging" / "publish-exclude.txt"
# The e-mail address the public commits carry (everyone can read it there), whatever git is configured with on the
# machine that publishes. GitHub's no-reply address shows the commits under the account without giving an address away.
PUBLIC_EMAIL = "ozgurneo@users.noreply.github.com"


def git(*args, env=None, check=True):
    r = subprocess.run(["git", "-C", str(ROOT), *args], capture_output=True, text=True, env=env)
    if check and r.returncode != 0:
        sys.exit(f"git {' '.join(args)} failed:\n{r.stdout}{r.stderr}")
    return r.stdout.strip() if r.returncode == 0 else None


def excluded_paths():
    paths = []
    for line in EXCLUDE_FILE.read_text(encoding="utf-8").splitlines():
        line = line.strip()
        if line and not line.startswith("#"):
            paths.append(line.rstrip("/"))
    if "private" not in paths:
        sys.exit(f"{EXCLUDE_FILE.name} must list private/ (it is what keeps that folder out of the public repository)")
    return paths


def main():
    ap = argparse.ArgumentParser(description=__doc__.split("\n")[0])
    ap.add_argument("-m", "--message", default="", help="message of the public commit (default: 'Update <date>')")
    ap.add_argument("--remote", default="public", help="name of the git remote of the public repository (default: public)")
    ap.add_argument("--branch", default="main", help="branch of the public repository (default: main)")
    ap.add_argument("--dry-run", action="store_true", help="show what would be published, change nothing")
    ap.add_argument("--yes", action="store_true", help="do not ask before pushing")
    args = ap.parse_args()

    if git("remote", "get-url", args.remote, check=False) is None:
        sys.exit(f"there is no git remote called '{args.remote}'. Once, with the public repository's address:\n"
                 f"    git remote add {args.remote} https://github.com/<owner>/<repository>.git")
    origin, public = git("remote", "get-url", "origin", check=False), git("remote", "get-url", args.remote)
    if origin and origin == public:
        sys.exit(f"'{args.remote}' and 'origin' are the same repository: the public one must be another one")
    if git("status", "--porcelain"):
        sys.exit("there are uncommitted changes: commit them first (what is published is the last commit, not the folder)")

    excluded = excluded_paths()
    git("fetch", "--quiet", args.remote, check=False)  # (an empty repository has nothing to fetch)
    parent = git("rev-parse", "--verify", "--quiet", f"refs/remotes/{args.remote}/{args.branch}", check=False)

    # The tree of HEAD without the excluded paths, built in an index of its own: neither the folder nor the real index is touched.
    with tempfile.TemporaryDirectory() as tmp:
        env = dict(os.environ, GIT_INDEX_FILE=str(Path(tmp) / "index"))
        git("read-tree", "HEAD", env=env)
        git("rm", "-r", "--quiet", "--cached", "--ignore-unmatch", "--", *excluded, env=env)
        tree = git("write-tree", env=env)

    files = git("ls-tree", "-r", "--name-only", tree).splitlines()
    leaked = [f for f in files if any(f == e or f.startswith(e + "/") for e in excluded)]
    if leaked:
        sys.exit(f"an excluded path is still in what would be published: {leaked[:5]}")
    kept_out = len(git("ls-tree", "-r", "--name-only", "HEAD").splitlines()) - len(files)

    print(f"from:  {origin or ROOT}  (commit {git('rev-parse', '--short', 'HEAD')})")
    print(f"to:    {public}  (branch {args.branch})")
    print(f"files: {len(files)} published, {kept_out} kept private ({', '.join(excluded)})")
    if parent:
        if git("rev-parse", f"{parent}^{{tree}}") == tree:
            print("nothing to publish: the public repository already has exactly these files")
            return
        print("changes against what is public now:")
        print(git("diff", "--stat", "--stat-width=100", parent, tree))
    else:
        print("the public repository is empty: this is its first commit")

    if args.dry_run:
        print("(dry run: nothing was changed)")
        return
    if not args.yes and input("publish this? [y/N] ").strip().lower() not in ("y", "yes"):
        print("not published")
        return

    message = args.message or f"Update {datetime.date.today().isoformat()}"
    who = dict(os.environ, GIT_AUTHOR_EMAIL=PUBLIC_EMAIL, GIT_COMMITTER_EMAIL=PUBLIC_EMAIL)
    commit = git("commit-tree", tree, *(["-p", parent] if parent else []), "-m", message, env=who)
    git("push", args.remote, f"{commit}:refs/heads/{args.branch}")
    git("fetch", "--quiet", args.remote, check=False)
    print(f"published as {commit[:7]}: \"{message}\"")


if __name__ == "__main__":
    main()
