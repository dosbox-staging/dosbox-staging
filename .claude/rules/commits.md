---
description: Git commit rules
globs: "**/*"
---

# Commits

- All commits must compile individually (this is enforced)
- Prefixes: `build:`, `ci:`, `docs:`, `style:`, `website:`
- Do NOT use `fix:`, `feat:`, `refactor:`, `test:` prefixes
- Style-only changes in their own `style:` commits; okay to include in
  functional commits if affecting ≤10-20 lines
- Documentation content: `docs:` prefix
- Website layout/theme: `website:` prefix
- Formatting-only changes: separate commit
- Never add Co-Authored-By lines to commits

# Before pushing

Check every commit of the branch, not just the last one. Repeat this after
rewriting history (rebasing, amending, or resolving conflicts). Use these
scripts instead of running `clang-format` or building the commits by hand.

1. Format each commit right after creating it:

       git diff --quiet HEAD && ./scripts/tools/format-commit.sh && { git diff --quiet HEAD || git commit -a --amend --no-edit; }

   This does nothing and fails if there are uncommitted changes to tracked
   files, so they can't end up in the commit; commit or stash them first. It
   also fails without amending if the formatter fails.

   The script only formats the lines touched by the latest commit. To format
   all commits of a branch, run the above on each commit with
   `git rebase --exec '<command>' <parent-branch>`.

2. Check that all commits compile and pass the tests:

       ./scripts/tools/compile-commits.sh <cmake-preset> [<first-commit>] --test

   - The CMake preset is mandatory. Use the standard preset of the platform
     (e.g., `debug-macos`); see `building.md`.
   - Without `<first-commit>`, all commits not in `main` are checked. For
     stacked branches, pass the first commit of the branch.
   - The script checks out each commit and deletes build directories, so run it
     in a separate Git worktree.

# Pull requests

- Follow `docs/CONTRIBUTING.md`, including the policy on the use of generative
  AI tools. The human contributor is responsible for the changes, and must
  engage with the reviewers themselves.
- Fill out every applicable section of `.github/pull_request_template.md`.
  Only tick the checklist items that are true, and leave the "I am a human" and
  self-review items for the contributor.
- Apply the appropriate labels.
- Update the PR description if later changes make it inaccurate.
- Ask for a go-ahead before pushing, or creating or editing PRs.
