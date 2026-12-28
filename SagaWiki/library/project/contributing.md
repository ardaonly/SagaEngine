# Contributing

Thank you for helping. Saga takes bug reports, small fixes, samples and
documentation; for anything larger, open an issue first so we can agree on
the shape before you spend time on it.

## Reporting a bug

Use **Feedback** in Saga, or open an issue on
[GitHub](https://github.com/ardaonly/SagaEngine/issues). Include:

- your platform and the output of `Saga --version`;
- a small project that shows the problem, or the sample it happens in;
- the steps, what you expected and what happened;
- the crash report, if Saga offered one.

## Sending a change

1. [Build Saga from source](../engine/building-from-source.md).
2. Keep the change in the module that owns it; the
   [repository map](../engine/repository-map.md) says which one. Add a test
   in that module's `Tests` folder.
3. Run `scripts\test.ps1 -L suite-quick` (or `scripts/test` on Linux) and fix
   what it finds.
4. If a creator would notice the change, add a line to `CHANGELOG.md` under
   `## [Unreleased]`, written for them.
5. Sign off every commit with `git commit -s`, and open a pull request.

Commit messages follow the conventional style the history uses:
`feat(editor): …`, `fix(net): …`, `docs(wiki): …`, a short summary in plain
words and, where it helps, a few lines on why.

## Sign-off and license

Saga uses the Developer Certificate of Origin 1.1. The `Signed-off-by` line
says that you wrote the change, or have the right to submit it, under the
license of the files it touches. A contribution is accepted under the license
those files have when it is merged.

Copied, adapted or generated material has to say where it came from and
under which license. Code from leaked, proprietary or unclear sources is never
accepted, however much it was changed. The full rules, with what to record
for third-party code, are in
[CONTRIBUTING.md](../../../.github/CONTRIBUTING.md).

## Documentation

Pages of this wiki are Markdown under `SagaWiki/library`. See
[Writing SagaWiki](../engine/documentation.md).
