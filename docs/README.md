# OpenRefract documentation

[AGENTS.md](../AGENTS.md) is the working policy. The documentation here is written for OpenRefract
from scratch; nothing is carried over from OpenBF2 except by rewriting it.

## Layout

| Folder | Contents |
| --- | --- |
| `decisions/` | One record per architecture decision: the question, the options, the choice and why. A later record can replace an earlier one; the replaced record says so. |
| `subsystems/<name>/` | Each native system's design, plan and progress. |
| `retail/` | The retail layer: the Battlefield 2 file formats and script conventions OpenRefract reads, and how each maps onto native data. |
| [`heritage/`](heritage/README.md) | Everything inherited from OpenBF2, unchanged. Reference only. |

A folder is created with its first document.

## Where to put new information

Keep working material out of the repository: investigation logs, hand-off notes, agent prompts and
run output. Fold anything a developer needs later into the subsystem's plan, a decision record, a
guide, or the source comment beside the code. Each guide states its contracts and limitations
directly and stands on its own.
