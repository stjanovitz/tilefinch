# Contributing to Tilefinch

This page is for contributors. Issues and pull requests are welcome.
Tilefinch is a spare-time project, so reviews and replies may take a while,
and development may pause between releases. This page is the short version;
the detailed conventions are in the two documents below.

## Licensing contributions

Check [LICENSE](LICENSE) before you contribute. For project files, the
path list and exceptions in Part A, section 1 determine which terms apply:

- **Engine paths (Part A).** Agree to the engine contributor terms below.
  This includes tests, documentation and build files in those paths, such
  as `embed/test-view.c` and `src/bootstrap/README.md`.
- **Other project files (Part B).** Contributions are MIT-licensed. For
  example, changes confined to `frontends/`, `examples/`, `tests/` or
  `docs/` do not need the engine agreement.
- **Third-party material.** Changes to third-party files, including
  patches, follow the license of the file changed.

Keep upstream licenses and attributions intact. Name any third-party code
in your pull request and confirm that you may contribute it.

### Engine contributor terms

These terms apply to each contribution you submit to the engine. The
Licensors are Steven Janovitz and Twin Cedar Software LLC, as the license
defines them.

1. **You keep your copyright.** You remain the owner of your contribution
   and may use it in any other way you like.
2. **Copyright license.** You grant each Licensor a non-exclusive,
   worldwide, royalty-free, irrevocable license to use, reproduce, modify,
   distribute and sublicense your contribution, in source and binary form.
   The Licensors may license it to others under Part A and under separate
   commercial licenses.
3. **Patent license.** You grant each Licensor, and everyone who receives
   your contribution from them, a non-exclusive, worldwide, royalty-free,
   irrevocable license to any patent claims you can license that your
   contribution necessarily infringes, alone or combined with the engine
   as it stood when you contributed.
4. **No payment.** Contributing gives you no right to payment or to any
   share of revenue, including revenue from commercial licenses.
5. **Your right to contribute.** The contribution is your own work, or you
   have named the parts that are not and have the right to submit them. If
   an employer or client has rights in your work, you have their
   permission to contribute it on these terms.

### How to agree

Each engine contributor must tick the box in the pull request or post
this statement in a comment. Use the commit hash of the version of
`CONTRIBUTING.md` you read on the target branch:

> I agree to the engine contributor terms in CONTRIBUTING.md at
> (terms commit hash) for these commits: (my commit hashes).

If you add or rewrite commits, post the statement again for the new hashes.
Maintainers: before merging or squashing, verify each contributor's
agreement covers the final engine changes. Keep a private record of who
agreed, the statement and its permalink, the terms revision, the covered
commits and their mapping to the merged commit. The checkbox is a manual
review step, not an automated check.

Do not post confidential documents in a pull request or issue. To discuss
the terms in private or ask about a commercial license, see
<https://twincedarsoftware.com> for contact information.

## Setup and workflow

[docs/DEVELOPMENT.md](docs/DEVELOPMENT.md) covers toolchain setup, CMake
presets, and the fast edit loop. The engineering conventions (memory budgets,
loop limits, PSP constraints, verification discipline, and commit style) are
in [AGENTS.md](AGENTS.md), and they apply to human contributors too.

## Test gates

The host gate every change must pass:

```sh
cmake --preset release
cmake --build build-preset-release
ctest --test-dir build-preset-release
```

The release preset is the canonical gate. For a faster loop, configure the
development preset fresh rather than trusting an old build tree.

Two policies to know before touching test baselines:

- **Never rebaseline a visual-fidelity regression away.** A fidelity floor
  moves only when the engine genuinely renders more faithfully, in the same
  commit as the improvement, with the reasoning recorded in
  [docs/FIDELITY.md](docs/FIDELITY.md). Every committed row must pass;
  lowering a floor to make a regression green is not an option.
- The PSP cross-build is a separate gate with a `.text` size limit; run it
  after any change that adds code paths or data tables (see
  [AGENTS.md](AGENTS.md)).

## Commits

Write an imperative subject line and a body that explains why. Commit at each
passed gate rather than batching a session's work into one commit.
