# xbuild: Guide for AI agents

## Submodules: DO NOT EDIT

Submodules (vendor/simpleidevice and any other git submodule) are READ-ONLY.
Never edit files inside a submodule.
Never run git commands that change a submodule's working tree.
If a submodule needs a fix or a new feature, make the change in the upstream repository (~/simpleidevice) first.
Then update the submodule commit pointer in this repository.
Do not leave uncommitted changes inside a submodule.

## Build

Use `./scripts/build.sh` to build xbuild.
