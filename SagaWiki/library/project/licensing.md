# Licensing

Saga is open source under the Mozilla Public License 2.0, with a few areas
under other licenses. Your own games are yours: Saga asks for no royalty, and
you choose the license of your code, scenes and art.

## Who licenses what

| Area | License |
| --- | --- |
| Engine, runtime, editor, tools, tests and build files | [MPL-2.0](../../../LICENSE) |
| Sample projects and templates under `Samples/` | [MIT](../../../Samples/LICENSE) |
| Saga Assets made for Saga | [CC BY 4.0](../../../LICENSES/CC-BY-4.0.txt) |
| Kenney and KayKit pieces in Saga Assets | CC0 |
| Documentation | As recorded for each file in the licensing policy |
| The experimental Forge tool | Apache-2.0 |
| Third-party libraries | Their own licenses, in [THIRD_PARTY_NOTICES.md](../../../LICENSES/THIRD_PARTY_NOTICES.md) |

## What MPL-2.0 means for you

- You can use Saga to make and sell games, open or closed.
- Your game's own code, scenes and assets are not covered by the MPL.
- If you change Saga's own files and ship them, you share those changed files
  under the MPL. Files you add yourself can stay under your license.

This is a summary, not legal advice. The license texts decide.

## Credits for Saga Assets

When your game uses Saga's own art, credit it as "Saga Assets by Arda
Koyuncu, licensed under CC BY 4.0". Each asset copied into a project brings an
`asset.json` with its credit, so the credits travel with the files.

## Where the rules are kept

- [`LICENSING.md`](../../../LICENSING.md) explains which license applies
  where.
- `Config/licensing/LICENSE_POLICY.toml` is the machine-readable record that
  the repository checks run against.
- `LICENSES/` holds every license text.

A change that moves files between license areas, or brings in new
third-party material, needs a matching change to the policy and the
notices. The licensing checks in the `quick` test suite fail when they
disagree.
