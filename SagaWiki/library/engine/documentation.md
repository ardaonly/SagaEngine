# Writing SagaWiki

SagaWiki is plain Markdown under `SagaWiki/library`, so every page reads on
GitHub as it does here. `scripts/wiki build` turns the pages into
`SagaWiki/index.html`, a single file that works offline and from GitHub
Pages.

## Changing a page

1. Edit the `.md` file under `SagaWiki/library`.
2. Run `python3 scripts/wiki build` to write `index.html` again.
3. Run `python3 scripts/wiki verify`. It fails when a link points at a page,
   a heading or a file that does not exist, when `index.html` is out of date,
   or when a page is not listed.
4. Commit the page and `index.html` together.

The **Publish SagaWiki** workflow builds, checks and publishes the site when
`main` changes.

## Adding a page

Add the file and an entry in `SagaWiki/wiki-library.json`:

```json
{
  "id": "hosting",
  "source": "library/multiplayer/hosting.md",
  "title": "Hosting and joining",
  "section": "Multiplayer",
  "summary": "Run the server of an exported game, share a join code and let friends in.",
  "tags": ["server", "join code", "UPnP", "port"]
}
```

The page starts with `# Hosting and joining`, the same title. Pages show in
the order they are listed, and each section's pages come one after another.
`featured` lists the pages shown as tiles on the home page.

`repository_coverage` names a page for every folder under
`Engine/Source/Runtime`, `Engine/Source/Editor`, `Engine/Source/Programs` and
`Tools`, so a new module without documentation shows up as a warning.

## What the reader understands

- Headings `##` to `####`, paragraphs, lists, tables, code blocks and quotes.
- `> [!NOTE]`, `> [!TIP]` and `> [!WARNING]` as the first line of a quote
  make a note, a tip or a warning box, as on GitHub.
- Links to another page (`../make/kit.md`) and to one of its headings
  (`../make/kit.md#templates`) open inside the wiki. Links to files outside
  `SagaWiki` open them on GitHub.
- Pictures under `SagaWiki/assets`, such as screenshots in
  `assets/editor`.
- `csharp` and `json` code blocks are colored with Saga's code colors.

## How to write

- Write for someone making a game first, and for someone working on the
  engine second. Say what to do and what happens.
- Use the names the editor shows: **Play**, **Server + 2 Players**,
  **Export Game**, in bold the first time.
- Keep sentences short and words plain. Explain a term the first time it is
  used, or link to the page that does.
- Show a small example rather than describing a large one.
- Say plainly when something does not work yet, and put it in
  [Known limitations](../project/known-limitations.md).
- Use American spelling, as the editor does: color, meter, favorites.

## The look

The reader follows Saga's visual identity: one accent color (Saga blue,
`#1F5EFF`), square corners, no shadows, thin rules and small capital labels
over headings. Its light and dark colors are the editor's SwissLight and
SwissDark palettes, and the logo is the Saga cat. The styles are in
`SagaWiki/assets/style.css` and the reader in `SagaWiki/assets/wiki.js`.
