# Heritage: the OpenBF2 documentation

This folder holds the documentation OpenRefract inherited from OpenBF2, moved here unchanged when
the project became an engine fork. It describes a reconstruction of the retail Battlefield 2 1.50
engine; its rules (retail fidelity, the issue workflow, binary evidence for every recovered body)
do not govern OpenRefract work. [AGENTS.md](../../AGENTS.md) does.

It stays useful as reference: the build guides still describe how the inherited targets build, the
architecture guide describes the inherited engine, and the ledgers and notes record what is known
about retail behaviour. These documents are not maintained; OpenRefract's own documentation
replaces them one by one.

[The old index](openbf2-docs-index.md) lists every guide. The root documents moved here too:
[ROADMAP.md](ROADMAP.md) (OpenBF2's roadmap) and [macOSplan.md](macOSplan.md).

## Paths in source comments

Source comments, tools and CI files written before the move cite these documents as `docs/<name>`
(for example `docs/retail-fixes.md` or `docs/tracks/game/frontier-closure.md`). Read such a path as
`docs/heritage/<name>`. The comments are left as they were; the tools that read the ledgers were
updated to the new paths.

## Evidence markers in inherited code

Inherited code carries OpenBF2's evidence markers. They remain as history and are not added to new
code:

| Marker | Meaning in OpenBF2 |
| --- | --- |
| `[INFERRED]` | A name, path, ordering or interpretation that fits but is not directly attested by the retail binaries. |
| `[UNRESOLVED]` | An observed call or value whose identity was not established; the raw evidence is kept beside it. |
| `[PLATFORM]` | Behaviour that differs between the retail Windows and Linux binaries, with both recorded. |
| `[CHOSEN, not recovered]` | Intentional scaffolding or policy, not a claim about retail behaviour. |
| `[FRONTIER]` | A known declaration or seam whose retail body was never written; a callable one prints its name and aborts. |
| `[TEMP]` | A test- or harness-only fixture. |
| `[RETIRE-WHEN: tag]` | Load-bearing debt, with the condition for removing it written beside it. |

[Retail fixes](retail-fixes.md) lists the deliberate changes from retail behaviour that OpenBF2
made before the fork; source comments cite its entries.
