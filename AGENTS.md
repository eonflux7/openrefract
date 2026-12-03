# OpenRefract Platform agent instructions

This is the canonical policy for every coding agent working in this repository. Tool-specific
instruction files import or point here instead of copying these rules. If guidance conflicts, the
owner's current request wins, then this file, then the subsystem documentation.

## Mission

OpenRefract Platform is a game engine forked from OpenBF2, a reconstruction of the Battlefield 2
1.50 engine. It is no longer a reconstruction: the goal is a modern, modular engine of our own.

The one compatibility promise is **retail content**: OpenRefract loads and runs the content of an
unmodified Battlefield 2 install (levels, meshes, textures, effects, `.con` and Python scripts).
Everything else is ours to design: the network protocol, the server, the client, the editor, file
formats for new content, and every engine system. OpenRefract does not promise to play with retail
clients or servers.

## The layering rule

Every design separates two layers:

- **The retail layer** is the only code that knows Battlefield 2: it reads retail file formats,
  technique names, flags and script conventions, and converts them into native data. It also holds
  the adapters that the inherited engine code still needs.
- **Native systems** (rendering, scene, materials, terrain, audio, UI, networking, simulation) are
  designed from scratch, modular and data-driven, with general inputs. They do not copy the shape
  of the retail system they replace.

Retail data that does not fit a native system is converted by the retail layer, at load time or in
a retail-owned module. Never add a native field, flag or special case for retail content. Native
systems must accept better content (higher resolution, new levels, more instances) without changes
to the retail layer.

Test for every piece: would it exist without retail content? Then it must not mention retail.

## Decisions

Architecture choices belong to the owner. When a task's scope and the existing design disagree, or
a choice changes the architecture, lay out the options with their tradeoffs and a recommendation,
and wait for the owner's decision; do not ask a bare A/B question. Judge options by cleanliness,
modularity, the layering rule and the target hardware (mid-range PCs).

Record each decision in `docs/decisions/` once it is made: the question, the options considered,
the choice and why. Subsystem plans link to the decisions they rest on. A decision stays in force
until a later record replaces it.

## Inherited code

Most of the tree is reconstructed Battlefield 2 engine code inherited from OpenBF2. Treat it as
working legacy code, not as a fidelity contract:

- Change it when a task needs to, after reading it and its callers. There is no requirement to
  preserve retail behaviour beyond what retail content needs in order to load and run.
- Keep its names. `Code/BF2/`, the `bf2_*` targets, `dice::hfe` and the `BF2_*` variables are not
  renamed. New native systems get their own neutral names and directories (as `Code/RendVk/`).
- When a native system replaces an inherited one, the retail-specific parts move into the retail
  layer, and the inherited system stays buildable until the owner decides to remove it.
- The OpenBF2 evidence markers (`[CHOSEN, not recovered]`, `[INFERRED]`, `[UNRESOLVED]`,
  `[PLATFORM]`, `[RETIRE-WHEN: ...]` and the rest) remain in existing code as history; their
  meaning is described in `docs/heritage/README.md`. Do not add them to new code and do not
  sweep them out.

When a task depends on what retail actually does (a file format, how content is read, a script
convention), establish it from the content and, where needed, the original binaries in IDA or
Ghidra. Do not guess formats or semantics; if the evidence is unavailable, say what is missing.

## Unfinished work fails loudly

Never add a `return true`, empty body, zero object or fake interface merely to make something link
or run. Unfinished code logs what was reached and stops, or refuses visibly; it never reports a
success it did not achieve.

The inherited `[FRONTIER]` bodies follow this rule: the first statement prints
`[FRONTIER] <qualified name> reached` to `stderr`, flushes, and aborts. Leave them in place until
the code behind them is written or the caller is replaced. Test fixtures belong under `Code/Tests`
and model only the condition their test needs.

## Working in the tree

- **Branches.** `main` is the trunk. Larger work runs on its own branch (such as `rend-vk`) and is
  merged or rebased when the owner decides. `origin` is the published repository,
  github.com/eonflux7/openrefract. The remotes `kr4uzi` (kr4uzi/OpenBF2) and `b2bf` (B2BF/OpenBF2,
  the original project) are sources of fixes, taken with `git cherry-pick -x`; both have pushing
  disabled. Their release tags are not pushed to `origin`.
- **Commits.** When a task is finished (its done condition met, its checks passed, its docs
  updated), commit it on the current branch without asking, in the branch's own message style.
  Push or open a pull request only when the owner asks, and never commit unfinished or failing
  work. A push to `main` starts CI (Linux only for now), so push finished states, not every commit.
- **The worktree may be dirty.** Run `git status --short` before editing and preserve every change
  you did not make. Never use `git reset --hard`, broad checkout, clean or mass deletion.
- **Small, scoped patches.** No broad formatting, line-ending churn or drive-by cleanup.
- **Build directories.** Use an agent-owned build directory; never reuse or delete someone else's.
- **Ports.** Port 16567 is reserved for the owner's sessions. Agent-run servers and clients use an
  explicitly configured other port (16697 is the usual test port), consistently across
  `sv.serverPort`, harness settings and the client's target.
- **The game install is read-only.** Never modify the retail install, original binaries or their
  databases; work against a separate game folder.
- **No working notes in the tree.** Investigation logs, dumps and run output go to a temporary
  directory, not into `Code/` or `docs/`.

## Licence and attribution

OpenRefract is licensed under GPL-3.0, as OpenBF2 is. Keep every existing licence and copyright
notice. Third-party code lives under `Code/BF2/External/` and `Code/*/External/` with its own
licence; use upstream sources instead of reversing third-party code. A cherry-picked fix keeps its
original author.

## Validation

Validate in proportion to the change, on the platforms it affects. Until OpenRefract has its own
build guide, the commands for each platform and preset are in `docs/heritage/building.md`. A
change to a shared header keeps every supported toolchain building.

Say exactly what a run proved. Compiling, linking, starting, reaching the menu, loading a level,
joining, spawning and playing are different results; never collapse them into "it works". Report
the configuration, content and duration of runtime checks.

## Documentation and reporting

- Documentation is written for OpenRefract from scratch; `docs/README.md` gives the layout.
  Subsystem plans and progress live in `docs/subsystems/<name>/`, decisions in `docs/decisions/`,
  the retail layer's formats in `docs/retail/`. Each document states its contracts and limitations
  directly and stands on its own.
- `docs/heritage/` holds the OpenBF2 documentation unchanged. Read it as reference; do not extend
  it. Source comments cite it by its old `docs/<name>` paths.
- The repository root holds only `AGENTS.md` and `README.md` among the documents.
- API comments state purpose, meaningful inputs, the return value and caller-visible preconditions
  or side effects. No banners, emoji, dates, addresses or investigation narratives in comments.
- When behaviour changes, update the affected guide in the same change.
- A change report states the files changed, the design or decision it follows, the checks run and
  their results, the paths not exercised, and any remaining unfinished boundary.

## Agent-tool compatibility

`AGENTS.md` is the single source of truth. `.claude/CLAUDE.md` imports it for Claude Code. Do not
add copies of these rules for other tools; change this file instead.
