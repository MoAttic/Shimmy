# Meta

This page defines how to write and maintain pages in `docs/`. The key words MUST, MUST NOT, SHOULD and MAY follow RFC 2119.

## Authority

- This page is the only page that holds rules about how documentation is written or updated.
- Every other page MUST state technical facts and behavioral contracts only.
- A topic page MUST NOT tell a contributor to add, move, rename or place a page, a line or a fact.
- `DocumentationMeta.md` MUST NOT exist. `Meta.md` replaces it with no redirect and no copy.

## Location

- Pages MUST live in `docs/`. No other documentation folder MAY exist.
- The `Wiki Sync` workflow mirrors `docs/` to the GitHub Wiki on push to main.
- Edits made in the GitHub Wiki web editor MUST NOT be expected to survive.
- Diagrams and screenshots MAY live in subfolders of `docs/`.

## Filenames

- Every Markdown filename MUST be PascalCase.
- Filenames MUST NOT contain hyphens, spaces or underscores.
- `_Sidebar.md` is the sole exception.
- A basename MUST be unique in `docs/`, nested folders included, so a flat wiki link never collides.
- `Home.md` and `Meta.md` MUST exist.
- `Home.md` MUST link to every topic page. `_Sidebar.md` MUST list every topic page.
- The names `Home`, `Meta`, `OriginalBugs` and `PointerHazards` belong to the handbook and no module takes them.

## Style

- Sentences MUST be short, plain and technical.
- A sentence MUST NOT pass 25 words and a paragraph MUST NOT pass 120 words.
- Pages MUST NOT contain ranting, filler or marketing language.
- Pages MUST NOT contain middle dot characters.
- Pages MUST NOT name private hosts, private tools or private paths.
- Pages SHOULD use lists over long paragraphs.
- Code names MUST be wrapped in backticks.
- A normative page MUST write RFC 2119 key words in capitals.

## Home page

- `Home.md` MUST be a clean guide breakdown with one link per topic page.
- `Home.md` MUST NOT have a Scope heading or a Rules heading.
- `Home.md` MUST link `Meta`.
- The block between the `cakeunbake:modules` markers of `Home.md` and `_Sidebar.md` is generated. It MUST NOT be edited by hand.

## Docblock tags

The code is the source of every module fact. A docblock is a `/** ... */` block that ends directly above its symbol.

- `@module` names what the unit is for. The block documents no symbol.
- `@behavior` states what a symbol does as seen from outside. Every public function and struct MUST have one.
- `@invariant` states what always holds around the symbol.
- `@bug` records a bug of the original game. The index is `OriginalBugs`.
- `@hazard` records a pointer or memory hazard. The index is `PointerHazards`.
- `@param`, `@return` and `@note` follow the javadoc rule of the linter.

Public means a non static function definition, and a struct or union defined in a header. A tag text MAY continue on the next lines.

```c
/**
 * @module Fixed step clock of the engine.
 */

/**
 * Advances the clock.
 * @behavior Runs as many fixed ticks as fit in dt.
 * @invariant The tick count never decreases.
 * @hazard The count wraps at 2 to the power 64.
 */
```

## Nested layout

- `cakeunbake spec` writes one page per module under `docs/Modules/`.
- A module is every unit that shares a folder and a stem. `actor.h` and `actor.c` make one module.
- Each source folder becomes one nested PascalCase folder. The root folders `src`, `source`, `include` and `inc` are dropped.
- The page basename is the PascalCase of the whole path.
- The folders `lib`, `sdk` and `Sdk` feed no module.
- A generated page starts with a marker comment. It MUST NOT be edited by hand.
- `OriginalBugs.md` and `PointerHazards.md` list every `@bug` and `@hazard` tag with a link to its symbol.

## Spec check parity gate

- `cakeunbake spec --check` writes nothing. It fails when a generated file is missing, stale, left over or untracked.
- `cakeunbake check` runs the same gate beside the wiki rules and the `@behavior` coverage.
- A commit MUST NOT land while either command exits non zero.
- Generated files MUST be committed with the code that changed them.
- A hand written fact MUST NOT repeat what a docblock already states.

## Bounds

- Every Markdown page MUST stay under 150 lines.
- Every Markdown page MUST stay under 8 KiB.
- A page that grows past a bound MUST be split into two topic pages.
- A split MUST add both pages to `Home.md` and `_Sidebar.md`.

## Maintenance

- A source change that moves a fact MUST update its page in the same commit.
- A moved file MUST be renamed on its page. The old path MUST NOT remain.
- A new page MUST be added to `Home.md` and `_Sidebar.md` in the same commit.
- A page SHOULD link to the topic page that owns a fact instead of repeating it.
- Links between pages MAY omit the `.md` extension.
