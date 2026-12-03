# What Juicebox changes in Darling

Branch `juicebox` of this fork is darlinghq/darling's master (the commit in `BASE.txt`) with the changes
[Juicebox](https://github.com/AttilaTheFun/juicebox) builds its Darling with: Apple's macOS userland in a Linux
container on arm64. Darling's parts live in repositories of their own (the submodules below `src/external`), so only
this repository's changes are commits here; each submodule's are a patch against the commit `BASE.txt` names for it.

| Layer | This repository | Submodules |
|---|---|---|
| arm64 Linux hosts (agent-sim's `patches/darling-arm64`: x86Sim's Darling changes merged, and the arm64 port) | the first commit on the branch | `arm64/<submodule>.patch` |
| Juicebox (what its `install.sh` and `patch-kernel.py` edit in place) | the commit after this file's | `juicebox/<submodule>.patch`, applied after `arm64/` |

Juicebox's own sources that are built into Darling's programs (applehost, and iokitd's `AppleServices.mm` and
`MetalHost.h`) stay in Juicebox's repository and are not repeated here.

To get the tree Juicebox builds: check out the branch, `git submodule update --init` the submodules named in
`BASE.txt` at its commits, and in each `git apply ../../../juicebox-patches/arm64/<name>.patch` and then
`juicebox/<name>.patch` where there is one.

Juicebox's scripts are the source of these files for now (they are regenerated from them); changes meant for
darlinghq go there as pull requests against the repository each belongs to.
