# Toolchain setup (Windows 11)

## Building from a fresh copy

You need Windows 10 or 11, about 30 GB of free space and your own legally owned disc images of the games you want to
build. Server fixes need only Python (step 4).

### 1. Install the tools

- [Git for Windows](https://git-scm.com/download/win)
- [Python 3.13](https://www.python.org/downloads/)
- [Visual Studio Build Tools 2026](https://visualstudio.microsoft.com/downloads/) with **Desktop development with
  C++**, in its default folder: `tools/vsenv.cmd` looks for it there.

### 2. Get the code and the toolkit

In **Git Bash**:

```
git clone https://github.com/<your name>/MK-3D-rollback.git
cd MK-3D-rollback
git clone https://github.com/TGP482/XboxXBERecomp.git external/XboxXBERecomp
git -C external/XboxXBERecomp checkout e0de3e44d10443c1c9aad512f36baf133cdd4a60
for p in recomp/patches/xboxxberecomp-*.patch; do git -C external/XboxXBERecomp apply "../../$p"; done
```

That toolkit version is the one the patches are made for. Then, in a **Command Prompt** in the same folder:

```
powershell -ExecutionPolicy Bypass -File tools\setup-windows.ps1 -Llvm
for %g in (mkda mkd mka) do mklink /J recomp\%g\sdk external\XboxXBERecomp
```

The first line downloads the compiler (860 MB).

### 3. Build the games

Set up every game you own. Much of the code is shared, so a fix for one can break another.

| Game | Folder | Disc it needs |
|---|---|---|
| Mortal Kombat: Deadly Alliance | `mkda` | USA, Rev 1 |
| Mortal Kombat: Deception | `mkd` | USA |
| Mortal Kombat: Armageddon | `mka` | USA |

In the **Command Prompt**, still in the project's main folder, copy each disc's files into place:

```
python tools\py\xiso.py "<your Deadly Alliance disc image>" --extract-all --out recomp\mkda\assets
python tools\py\xiso.py "<your Deception disc image>" --extract-all --out recomp\mkd\assets
python tools\py\xiso.py "<your Armageddon disc image>" --extract-all --out recomp\mka\assets
```

Then build them. Skip the lines of a game you don't have.

Deadly Alliance:

```
tools\llvmenv.cmd cmake -S recomp\mkda --preset release
tools\llvmenv.cmd cmake --build recomp\mkda\out\build\release
```

Deception:

```
tools\llvmenv.cmd cmake -S recomp\mkd --preset release
tools\llvmenv.cmd cmake --build recomp\mkd\out\build\release
```

Armageddon:

```
tools\llvmenv.cmd cmake -S recomp\mka --preset release
tools\llvmenv.cmd cmake --build recomp\mka\out\build\release
```

Each first build takes a few minutes on a fast PC, longer on a slower one. Later builds only redo what changed. The games
are then:

- `recomp\mkda\out\build\release\MKDA.exe`
- `recomp\mkd\out\build\release\MKD.exe`
- `recomp\mka\out\build\release\MKA.exe`

The disc files in `assets` are git-ignored: never commit them.

### 4. Launcher and server

[LAUNCHER.md](LAUNCHER.md) covers both: *Launcher > Build*, *Server > Run it locally* and *Server > Tests*. Test online
play against your own local server, not the official one.

The rest of this page is the project's own notes.

## The development PC

State of that machine on 2026-10-24 and what each piece is for.

### Present

| Tool | Where | Used for |
|---|---|---|
| Git | `C:\Program Files\Git` | everything |
| Visual Studio Build Tools 2026 (MSVC 14.50, Windows SDK 10.0.26100) | `C:\Program Files (x86)\Microsoft Visual Studio\18\BuildTools` | GekkoNet, GGPO, launcher, host tools |
| CMake 4.2 and Ninja (bundled with the Build Tools) | `...\Common7\IDE\CommonExtensions\Microsoft\CMake` | all C++ builds; `tools/vsenv.cmd` puts them on PATH |
| LLVM 23.1.4 (Clang, LLD), portable | `external/llvm/clang+llvm-23.1.4-x86_64-pc-windows-msvc/bin` | XboxXBERecomp compiles its lifted C++ with `clang++` and links with `lld`; the winget installer needs an elevation prompt this session could not answer, so the release tarball is unpacked in place instead |
| Python 3.13 | `%LOCALAPPDATA%\Programs\Python\Python313` | `tools/py/*`, the toolkits' scripts (`capstone` for xboxrecomp) |
| Ghidra 12.1.4 | `external/ghidra/ghidra_12.1.4_PUBLIC/` | engine map; x86 support is built in |
| Java 26 | | Ghidra (needs 21+) |
| winget 1.29 | | installs |

Not present: xemu, Cxbx-Reloaded binaries (sources are cloned for study).

## Install commands

```
powershell -ExecutionPolicy Bypass -File tools/setup-windows.ps1 -Llvm     # 860 MB tarball from llvm/llvm-project releases, unpacked under external/llvm
python -m pip install capstone
```

## Dumps

Disc images are read in place from wherever you keep your own dumps;
executables are extracted into `orig/<game>/` (git-ignored):

```
python tools/py/xiso.py "<image.xiso.iso>" --list
python tools/py/xiso.py "<image.xiso.iso>" --extract default.xbe --out orig/<game>
python tools/py/xiso.py "<image.xiso.iso>" --extract-all --out orig/<game>     # full disc contents, for the port's data folder
python tools/py/xbe_info.py orig/<game>/default.xbe --json research/<game>/xbe_info.json
```

## Rollback libraries

`powershell -File tools/build-deps.ps1 -Targets GekkoNet,ggpo` builds both as
static libraries into `build/<name>/` with MSVC + Ninja (GGPO needs
`-DCMAKE_POLICY_VERSION_MINIMUM=3.5`, already in the script). Both built
clean on 2026-10-24: `build/GekkoNet/GekkoLib/GekkoNet_STATIC.lib`,
`build/ggpo/lib/x64/Release/GGPO.lib`.

If a policy blocks the script, the same by hand:

```
tools\vsenv.cmd cmake -S external/GekkoNet -B build/GekkoNet -G Ninja -DCMAKE_BUILD_TYPE=Release -DBUILD_SHARED_LIBS=OFF
tools\vsenv.cmd cmake --build build/GekkoNet --parallel
```

## Ghidra helpers

`tools/ghidra/ApplyNames.java` applies `NAME = 0xADDR` lists (symbol database
output, the recompiler config) to a program; `tools/ghidra/DecompileFuncs.java`
decompiles the functions containing given addresses to a text file. Both run
headless: `analyzeHeadless <project dir> <name> -process mkd.exe -noanalysis
-postScript DecompileFuncs.java out.txt 0x12D950 ... -scriptPath tools\ghidra`.

## Recompiler toolkits

- `external/XboxXBERecomp` (primary): see `docs/research/xboxxberecomp.md`
  for the pipeline. Needs Clang, LLD, Ninja, CMake; fetches Zydis, toml++,
  Dear ImGui and SDL3 itself.
- `external/xboxrecomp` (secondary): Python 3.10+ with `capstone`, VS 2022+
  or Clang, CMake 3.20+.
- `external/XbSymbolDatabase`: OOVPA signature catalogue used to name XDK
  functions in the XBEs.

## Game data

Never in the repo. `orig/` is git-ignored and `.xbe`, `.xiso`, `.iso` are
ignored everywhere.
