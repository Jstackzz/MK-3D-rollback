# Contributing to Project 3DO

Thanks for wanting to help. Please read this page before you start.

## What is accepted

**Only bug fixes and performance fixes.**

| Accepted | Not accepted |
|---|---|
| Crashes, freezes and hangs | Gameplay changes of any kind |
| Desyncs, connection and netplay bugs | Character balance: damage, frame data, hitboxes, reach, combos |
| Graphics, sound or controller bugs | New moves, characters, stages, costumes or modes |
| Launcher, server and build bugs | New features, or a new look for the launcher |
| Making something faster or smoother, with the same result on screen | Changing the 60 FPS cap or the game's speed |

Corrections to the docs for any of the accepted work are welcome too.

A pull request that changes how a game plays will be closed, however good it is. If a bug can't be fixed without
changing how the game plays, open an [issue](https://github.com/Jstackzz/MK-3D-rollback/issues) and ask first.

Jstackzz reviews every pull request and decides what goes in. An accepted fix reaches players in a later release, not
at the moment it is merged.

## Rules for every pull request

- **One fix per pull request**, as small as it can be. No unrelated clean-up or reformatting.
- **Never add anything from the games**: no disc images, `.xbe` files, extracted files, music, art, or code
  decompiled or generated from them. Use your own legally owned copy.
- **Keep online play in step.** Both players' PCs must work out exactly the same match. Code that runs inside a match
  must not depend on the real clock, the PC's speed, unseeded random numbers, or anything only one player has.
- **No secrets or personal data**: passwords, keys, IP addresses, or logs with players' names in them.
- **Test against your own local server**, not the official one.
- **Only send code you have the right to share.** It is released under this project's [MIT license](LICENSE). Say so if
  any of it comes from another project.

## Sending a fix

1. Look through the [issues](https://github.com/Jstackzz/MK-3D-rollback/issues) first. For anything big, open one and
   ask before you write it.
2. Fork this repository and make a branch from `main`.
3. Set up your PC with [docs/SETUP.md](docs/SETUP.md), make the fix and test it.
4. Open a pull request to `main` and fill in the form.

## Testing

| You changed | Test |
|---|---|
| `server/` | `python -m pytest server/tests` passes. Add a test for the bug if you can. |
| `launcher/` | It builds, starts, and the page you changed works. |
| `recomp/<game>/` | That game builds, starts, and a whole fight plays. |
| `recomp/common/` or `recomp/patches/` | All three games share this code: test every game you own and say which you couldn't. |
| Netplay or rollback | A whole online match between two copies of the game with no desync. |

For a performance fix, give numbers from before and after, and your processor and graphics card.

If you couldn't test something, say so. That is fine, and it helps the review.

## Reporting a bug without fixing it

Open an [issue](https://github.com/Jstackzz/MK-3D-rollback/issues) with the game, your version, what you did, what
happened and what you expected.
