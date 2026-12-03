# M6.13 The session

Status: see the [index](../m6-retail-finish.md). After M6.3.

## Scope

A networked session with the Vulkan client.

- The Linux dedicated server built from this tree, run on the test port (never 16567), with bots.
- A script that joins it through the menu's multiplayer page, plays, disconnects and rejoins, follows
  a server map change, and quits.
- The stability run: its length and players set here, on the four maps.

## Done when

The join, rejoin and map change work, and the stability run passes with its configuration and
length in the notes.

## Notes

- 2026-12-03: dropped by the owner (index, "the session dropped"): networked play with bots was
  tested by hand on the Vulkan build.
