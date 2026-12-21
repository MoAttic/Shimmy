# Documentation Meta

This page defines how to write and maintain pages in `docs/`. The key words MUST, MUST NOT, SHOULD and MAY follow RFC 2119.

## Location

- Pages MUST live in `docs/`. No other documentation folder MAY exist.
- The `Wiki Sync` workflow mirrors `docs/` to the GitHub Wiki on push to main.
- Edits made in the GitHub Wiki web editor MUST NOT be expected to survive.
- Diagrams and screenshots MAY live in subfolders of `docs/`.

## Filenames

- Every Markdown filename MUST be PascalCase.
- Filenames MUST NOT contain hyphens, spaces or underscores.
- `_Sidebar.md` is the sole exception.
- `Home.md` MUST exist and MUST link to every topic page.
- `_Sidebar.md` MUST list every topic page.
- `DocumentationMeta.md` MUST exist.

## Style

- Sentences MUST be short, plain and technical.
- Pages MUST NOT contain ranting.
- Pages MUST NOT contain filler or marketing language.
- Pages MUST NOT contain middle dot characters.
- Pages MUST NOT name private hosts, private tools or private paths.
- Pages SHOULD use lists over long paragraphs.
- Code names MUST be wrapped in backticks.

## Home page

- `Home.md` MUST be a clean guide breakdown with one link per topic page.
- `Home.md` MUST NOT have a Scope heading or a Rules heading.
- Rules for a topic MUST live on that topic page.

## Bounds

- Every Markdown page MUST stay under 150 lines.
- Every Markdown page MUST stay under 8 KiB.
- A page that grows past a bound MUST be split into two topic pages.
- A split MUST add both pages to `Home.md` and `_Sidebar.md`.

## Maintenance

- A source change that moves a fact MUST update its page in the same commit.
- A moved file MUST be renamed on the page. The old path MUST NOT remain.
- A new page MUST be added to `Home.md` and `_Sidebar.md` in the same commit.
- A page SHOULD link to the topic page that owns a fact instead of repeating it.
- Links between pages MAY omit the `.md` extension.
