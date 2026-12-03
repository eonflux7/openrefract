# OpenRefract Platform

OpenRefract Platform is an open game engine that runs the content of Battlefield 2 1.50 on modern
systems. It began as a fork of OpenBF2's reconstruction of the original engine and is now developed
as an engine of its own: new systems are designed from scratch, and the retail content is brought
in through a separate import layer.

The engine is in progress. Much of it is still the inherited reconstruction, and parts are
unfinished; a successful build does not mean a playable game. Battlefield 2 itself is not included:
you need your own copy of the game's content.

## Documentation

- [AGENTS.md](AGENTS.md): the working rules, including the layering rule between native systems
  and the retail layer, and what a change must validate.
- [docs](docs/README.md): the documentation index.
- [docs/heritage](docs/heritage/README.md): the documentation inherited from OpenBF2, including
  its build guides, until OpenRefract's own replace them.

## Origins and licence

OpenRefract Platform is derived from [kr4uzi's OpenBF2](https://github.com/kr4uzi/OpenBF2), itself a
fork of the original [OpenBF2](https://github.com/B2BF/OpenBF2) project, and is distributed under the
same [GNU General Public License v3.0](LICENSE). The authors of those projects keep the copyright of
their work.

Battlefield 2 is a trademark of Electronic Arts Inc. OpenRefract Platform is not affiliated with or
endorsed by Electronic Arts or DICE.
