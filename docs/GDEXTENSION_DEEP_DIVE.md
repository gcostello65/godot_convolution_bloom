# The GDExtension Boilerplate, Explained Exhaustively

This document explains, in pedantic detail, everything that makes up the
`bloomglareeffect` GDExtension in this repository: every file, every line
of C++, every build-system decision, and every piece of Godot machinery
involved in getting a custom C++ class to appear inside the Godot editor.
Nothing here assumes you already know what a GDExtension is.

If you already know Godot's extension model cold, skip to
[§6](#6-register_typeshpp--register_typescpp-the-entry-point) and
[§8](#8-bloomglareeffect-the-deep-dive) — those are where the actual
project-specific code lives. Everything before that is background on the
machinery those files plug into.

## Table of contents

1. [What a GDExtension actually is](#1-what-a-gdextension-actually-is)
2. [Repository and git mechanics](#2-repository-and-git-mechanics)
3. [The godot-cpp submodule](#3-the-godot-cpp-submodule)
4. [SConstruct: the build script, line by line](#4-sconstruct-the-build-script-line-by-line)
5. [The `.gdextension` descriptor file](#5-the-gdextension-descriptor-file)
6. [register_types.hpp / register_types.cpp: the entry point](#6-register_typeshpp--register_typescpp-the-entry-point)
7. [PSFProvider: a minimal Resource subclass](#7-psfprovider-a-minimal-resource-subclass)
8. [BloomGlareEffect: the deep dive](#8-bloomglareeffect-the-deep-dive)
9. [How I verified any of this actually works](#9-how-i-verified-any-of-this-actually-works)
10. [What is genuinely not implemented](#10-what-is-genuinely-not-implemented)
11. [Glossary](#11-glossary)

---

## 1. What a GDExtension actually is

Godot has three ways to add native (C/C++) code to the engine:

1. **Engine modules** — C++ code compiled *into* the Godot engine binary
   itself. Requires forking/recompiling Godot from source. Not what this
   project does.
2. **GDNative** (Godot 3.x, now dead) — the predecessor to GDExtension.
3. **GDExtension** (Godot 4.x) — a **shared library** (`.dll` / `.so` /
   `.dylib`, or a `.framework` bundle on macOS) that the *stock,
   unmodified* Godot editor/runtime loads at startup via `dlopen()` /
   `LoadLibrary()`, the same way a browser loads a plugin. This is what
   `bloomglareeffect` is.

The critical property of GDExtension is that **the engine has no
compile-time knowledge of your code at all**. Godot ships a stable C ABI
(a big struct of function pointers, defined in
`godot-cpp/gdextension/gdextension_interface.h`) and a JSON description of
every engine class, method, and constant it exposes
(`godot-cpp/gdextension/extension_api.json`, ~490 KB for this Godot
version). Your shared library exports exactly one C function with a
well-known name; the engine calls it, hands it a pointer to that
function-pointer struct, and from that point on your code and the engine
talk to each other exclusively through function pointers, never through
shared C++ vtables or headers. This is precisely why it works even though
your GDExtension was compiled by a completely different compiler/toolchain
than the Godot binary you're loading it into — there is no C++ ABI
dependency between the two, only a C ABI one.

`godot-cpp` (§3) exists so you don't have to talk to that raw C ABI by
hand. It's a code-generated C++ wrapper library that turns the ugly
function-pointer struct into normal-looking C++ classes
(`RenderingDevice`, `Resource`, `CompositorEffect`, …) with normal-looking
methods. Everything in `src/` in this repo is written against godot-cpp's
C++ API, never against the raw `gdextension_interface.h` C API directly
(except for one struct type, `GDExtensionInitialization`, which the
low-level entry point in `register_types.cpp` still has to touch — see
§6).

---

## 2. Repository and git mechanics

### 2.1 Why this is its own git repository

`godot_convolution_bloom/` sits inside `~/Documents/dev/c++/`, which is
itself the root of an unrelated pre-existing git repository (a Vulkan
renderer called `BuffkinzEngine`, with its own history going back to
`335dc6e`). Nesting this project's files inside that repo would mean every
commit here shows up mixed into an unrelated project's history, and
`git submodule add` (needed for godot-cpp, see §3) requires the directory
it's added into to itself be a git repository — you cannot nest a
submodule one level below a repo root arbitrarily and expect clean
tracking.

So the very first thing done here was:

```sh
git init
git remote add origin git@github.com:gcostello65/godot_convolution_bloom.git
git branch -m main
```

`git init` creates a brand new, independent `.git` directory scoped to
`godot_convolution_bloom/` only — from git's perspective this directory
is now its own universe; the parent `BuffkinzEngine` repo doesn't know
this directory exists (until you inspect its `git status`, in which case
it just sees `godot_convolution_bloom/` as one big untracked directory,
same as any other file it doesn't own). `git branch -m main` renames the
implicit initial branch from git's legacy default (`master`) to `main`,
matching this repo's convention (and the sibling `godot_spatial_audio`
project's convention).

### 2.2 `.gitignore`

```
# SCons
.sconsign.dblite
.scons_cache/
compile_commands.json
src/**/*.os
src/**/*.o

# Build output
demo/bin/*.o
demo/bin/*.os
demo/bin/*.a
demo/bin/*.so
demo/bin/*.dll
demo/bin/*.dylib
demo/bin/*.framework/

# Godot
demo/.godot/
.DS_Store

# IDE
.idea/
```

Walking each block:

- **`.sconsign.dblite`** — SCons's own build-state database (a small
  SQLite-like file recording content hashes/timestamps of every file it
  has ever built, so it knows what's stale on the next run). Purely local
  build cache; regenerated automatically, meaningless to anyone else's
  checkout, and would just cause spurious diffs if committed.
- **`.scons_cache/`** — an optional SCons object-file cache directory
  (not currently enabled via `CSCACHE`/`SCONS_CACHE` env vars in this
  project, but ignored defensively in case it ever is).
- **`compile_commands.json`** — a `clangd`/CLion IntelliSense database
  (see §10-adjacent IDE section below). Machine- and checkout-path
  specific (it embeds absolute paths), regenerated on demand via
  `scons compiledb=yes`, never meant to be shared.
- **`src/**/*.os`, `src/**/*.o`** — SCons's convention on this project is
  to drop compiled object files *next to* their source file inside
  `src/`, rather than into a separate `build/` directory (this is
  godot-cpp's own default behavior, inherited since our `SConstruct`
  calls into `godot-cpp/SConstruct` for the base environment). Without
  this rule, every `.cpp` file would grow a same-named `.os` sibling that
  `git status` would flag as an untracked binary.
- **`demo/bin/*.o` / `*.os` / `*.a` / `*.so` / `*.dll` / `*.dylib` /
  `*.framework/`** — the actual *linked* build products: the shared
  library (or, on macOS, the whole `.framework` bundle directory) that
  the `demo/` Godot project loads at runtime. These are regenerated by
  `scons` and are multiple-hundred-KB binaries — build output, not
  source, so they're excluded exactly like `.o` files would be in any
  other compiled-language repo. Only the *descriptor* that points at
  them (`demo/bin/bloom_extension.gdextension`, plain text) is tracked.
- **`demo/.godot/`** — Godot's own per-checkout editor cache: imported
  asset metadata, thumbnail cache, the `uid_cache.bin` file,
  `extension_list.cfg` (which `.gdextension` files it discovered), etc.
  Entirely regenerated the first time anyone opens `demo/` in the editor;
  never meant to be version-controlled (this matches Godot's own official
  guidance and every Godot project template's `.gitignore`).
- **`.DS_Store`** — macOS Finder's per-directory metadata litter file.
  Standard to ignore on any macOS-developed repo.
- **`.idea/`** — JetBrains IDE (CLion/RustRover/etc.) project
  configuration. User- and machine-specific (window layouts, run
  configuration paths), not something a second developer cloning this
  repo would want inherited from your machine.

There is a second, separate `.gitignore` at `demo/.gitignore` containing
just `.godot/` — this one is scoped to make Godot's own project-generator
tooling happy (Godot itself writes a starter `.gitignore` with exactly
this content into new projects; kept for consistency with the sibling
`godot_spatial_audio` project's layout even though the root `.gitignore`
already covers the same path via `demo/.godot/`).

### 2.3 The PDF removal (and why it required a force-push)

Early on, `docs/Glare-bloom-1995.pdf` — a copy of the Kawase & Spencer
1995 physically-based glare paper this project's bloom algorithm is
conceptually based on — was committed by mistake. It is not something
this repository's owner authored or holds rights to redistribute, so it
was removed. Because it had already been pushed as part of the very first
commit (the repo's root commit, with nothing before it), a normal
`git rm` + new commit would have left the PDF fully recoverable from that
first commit's history forever (anyone could `git show <first-commit>:
docs/Glare-bloom-1995.pdf` and get the file back, even after a later
commit deletes it — git never truly deletes a blob just because a later
commit stops referencing it, as long as *some* reachable commit still
does).

The only way to actually remove it from history, given it's in the root
commit, is to rewrite that commit:

```sh
git commit --amend --no-edit          # after re-staging README+deletion without the PDF
git push --force-with-lease origin main
```

`--amend` replaces the tip commit in place rather than adding a new one
on top — since the PDF-containing commit *was* the tip (it was the only
commit in the repo at that point), amending it means the PDF-containing
tree object is no longer referenced by anything reachable from `main`,
and it becomes eligible for eventual garbage collection. `--force-with-
lease` (rather than a bare `--force`) is the safety-checked version of a
force-push: it refuses to overwrite the remote branch if someone else has
pushed to it since you last fetched, preventing you from silently
clobbering someone else's concurrent work — here it succeeded because
this repo's `main` had exactly one push in its history (mine) and nothing
had landed in between.

The same asset-ownership question applies to the Synty POLYGON Knights
source files under `demo/assets/synty_knights/` — those are from a paid
Synty Store asset pack, not authored in this repo. They were kept
(committed) rather than gitignored, on the explicit basis that Synty's
standard EULA is understood to permit redistributing source assets as
part of a project repository you control, unlike a stranger's arbitrary
copyrighted PDF. That's a licensing judgment call, not a technical one —
flagged here for the record.

---

## 3. The godot-cpp submodule

### 3.1 What a git submodule is, mechanically

A git submodule is **not** a copy of another repository's files tracked
inside your repository. It is a single special entry in your repo's tree
— visible in `git ls-tree` as mode `160000` ("commit" / gitlink), rather
than the usual `100644` (regular file) or `040000` (subdirectory) — that
records exactly one thing: *the exact commit SHA of another repository*.
`.gitmodules` (a plain tracked text file) is what maps that gitlink entry
to an actual clone URL and local path:

```ini
[submodule "godot-cpp"]
	path = godot-cpp
	url = https://github.com/godotengine/godot-cpp
	branch = 4.5
```

`godot-cpp/` itself — the directory — is **not** tracked by this repo at
all beyond that one 160000 gitlink entry pointing at commit `60b5a41...`.
It is, from this repo's point of view, a foreign checkout that happens to
live at that path. This is why `git clone` of this repo, by default,
leaves `godot-cpp/` as an *empty directory* — cloning a repo does not
recursively clone its submodules unless you ask it to
(`git clone --recurse-submodules`, or after the fact
`git submodule update --init --recursive`, both documented in this
repo's `README.md`).

`branch = 4.5` in `.gitmodules` is metadata for humans/tooling (e.g.
`git submodule update --remote` would use it to know which upstream
branch to track if you ever wanted to bump the pinned commit) — it does
**not** mean the submodule floats and auto-updates. The actual version
used is always the pinned SHA in the gitlink, full stop, regardless of
what that branch's tip has moved to upstream. Bumping godot-cpp to a
newer commit is a deliberate, explicit action
(`cd godot-cpp && git checkout <new-sha> && cd .. && git add godot-cpp &&
git commit`), never something that happens implicitly.

### 3.2 Why the `4.5` branch specifically, and why a submodule at all

godot-cpp's branches map to Godot **minor** version lines (`4.0`, `4.1`,
… `4.5`, `master` for the current in-development version). The bindings
generated on a given branch are generated from *that* Godot version's
`extension_api.json` — using a mismatched branch (e.g. godot-cpp's `4.1`
branch against a Godot 4.6 editor) risks referencing classes/methods/
enum values that don't exist in the engine you're actually loading into,
or missing ones that do. `4.5` was chosen because it's what the sibling
`godot_spatial_audio` project in this same developer's workspace already
uses successfully against a real, currently-installed Godot 4.6.3 editor
— a known-good pairing, rather than an unverified guess. (Godot 4.x
GDExtension binaries are meant to be forward-compatible within reason —
this is exactly what `compatibility_minimum` in the `.gdextension` file,
§5, communicates to the loader — so a `4.5`-branch build loading fine
into a `4.6.3` editor is expected, not a coincidence.)

A submodule (rather than vendoring — copying godot-cpp's source directly
into this repo) is the standard, Godot-documented way to consume it,
because:

- godot-cpp is itself hundreds of files and, once built, produces a
  multi-hundred-MB static library (`libgodot-cpp.<platform>.<target>.
  <arch>.a`) per platform/config combination — vendoring the *source*
  is fine size-wise, but there's no reason to duplicate an entire
  external project's git history into this one.
- It keeps a hard, explicit, auditable pin (the gitlink SHA) on exactly
  which upstream commit is being built against, rather than an implicit
  "whatever version happened to be installed on someone's machine."

### 3.3 What actually lives inside `godot-cpp/` once initialized

```sh
git submodule add -b 4.5 https://github.com/godotengine/godot-cpp godot-cpp
git submodule update --init --recursive
```

The first command clones godot-cpp at the tip of its `4.5` branch into
`godot-cpp/`, and records that resulting commit SHA (`60b5a41...`,
tagged upstream as `godot-4.5-stable-27-g60b5a41`) as the gitlink entry
in this repo. The second command is the general "make sure every
submodule, and any submodules *those* submodules have, are checked out"
command — godot-cpp itself has no nested submodules for this particular
Godot 4.x branch (it used to, for `godot-headers`, on much older
versions), so this step is a no-op here in practice, but it's the
correct/idiomatic command to run unconditionally regardless of whether a
given dependency happens to nest further.

Two subdirectories matter for this project specifically:

- **`godot-cpp/gdextension/`** — contains `extension_api.json` (the full
  JSON dump of every class/method/enum/constant the target Godot version
  exposes to extensions) and `gdextension_interface.h` (the raw C ABI
  struct definition mentioned in §1). These two files are the actual
  *contract* with the engine; everything else in godot-cpp is generated
  *from* them.
- **`godot-cpp/gen/`** — the generated C++ binding source, produced by
  `godot-cpp/binding_generator.py` reading `extension_api.json`, as part
  of the `scons` build (§4). This is where files like
  `godot-cpp/gen/include/godot_cpp/classes/compositor_effect.hpp` live —
  every single engine class exposed to GDExtension gets one generated
  header + one generated `.cpp` here, each starting with the literal
  comment `// THIS FILE IS GENERATED. EDITS WILL BE LOST.` This is *why*
  `compositor_effect.hpp`, `render_data.hpp`,
  `render_scene_buffers_rd.hpp`, `rendering_device.hpp`, etc. — every
  Godot engine class this project's C++ code includes — exist as
  buildable headers at all: nobody hand-wrote them, they were generated
  from Godot 4.5's own API description the first time `scons` ran in
  this repo.

### 3.4 `GDEXTENSION_CLASS` vs. `GDCLASS`

Every generated wrapper class in `godot-cpp/gen/` (e.g. `CompositorEffect`
itself) is declared with the macro `GDEXTENSION_CLASS(ThisClass,
BaseClass)`. This project's *own* classes (`BloomGlareEffect`,
`PSFProvider`) are declared with `GDCLASS(ThisClass, BaseClass)` instead
— a related but distinct macro. The difference: `GDEXTENSION_CLASS` wires
a C++ wrapper up to an engine class that *already exists* on the C++ side
of the engine and merely needs proxying; `GDCLASS` is for classes that
exist **only** in this extension and need to be registered as genuinely
new types the engine has never heard of (method binding, property lists,
virtual method override detection, the works — see §6.3). Both expand to
broadly similar boilerplate (a `get_class_static()` override, parent-class
tracking, casting support) but only `GDCLASS` sets up everything needed
for `ClassDB::register_class<T>()` (§6.3) to actually work on a brand-new
type.

---

## 4. SConstruct: the build script, line by line

### 4.1 Why SCons

Godot's own engine build system is SCons (a Python-based build tool,
older and less common today than CMake/Ninja, but chosen by Godot years
ago and never migrated away from). godot-cpp inherits SCons for
consistency, and every GDExtension project conventionally does too, so
that `env = SConscript("godot-cpp/SConstruct")` (line 5) can hand back a
fully pre-configured SCons "environment" object — compiler flags,
per-platform toolchain selection, the `platform=`/`target=`/`arch=`
command-line argument parsing, etc. — without this project's own
`SConstruct` needing to reimplement any of that. `CMakeLists.txt` and
`compile_commands.json` also present in this repo exist purely for
CLion's IntelliSense/indexing (see the note at the end of this section) —
**scons is the only thing that actually produces the built library.**
CMake never invokes a real compile here.

### 4.2 The file itself

```python
#!/usr/bin/env python
import os
import sys

env = SConscript("godot-cpp/SConstruct")
extension_name = "bloomglareeffect"
```

`SConscript(...)` executes godot-cpp's own `SConstruct` as a subordinate
build script and captures the `env` (SCons "Environment" — think of it as
a big dictionary of build configuration plus methods like
`.SharedLibrary()` that know how to invoke the right compiler/linker
incantations for the currently-selected platform) it constructs and
returns. This single line is what pulls in every one of godot-cpp's
`scons platform=... target=... arch=...` command-line switches — none of
that argument parsing is reimplemented in this file.

```python
# Recursively include all C++ sources and header folders under src/.
source_dirs = []
sources = []
for root, dirs, files in os.walk("src"):
    dirs[:] = [directory for directory in dirs if not directory.startswith(".")]
    source_dirs.append(root)
    sources.extend(
        os.path.join(root, file)
        for file in files
        if file.endswith(".cpp")
    )

env.Append(CPPPATH=source_dirs)
```

`os.walk("src")` recursively visits every directory under `src/`
(currently `src/`, `src/BloomGlareEffect/`, `src/PSFProvider/`),
yielding, for each, the directory path plus its immediate subdirectories
and files. `dirs[:] = [...]` is the standard `os.walk` idiom for
*pruning* the walk in place — filtering `dirs` before the loop continues
into it stops `os.walk` from descending into anything starting with `.`
(e.g. a stray `.git` or editor-swap directory, were one ever created
under `src/`; currently a no-op safeguard since nothing under `src/`
starts with a dot, but cheap insurance). Every directory visited gets
appended to `source_dirs` (used below purely as an *include path* list,
so `#include "PSFProvider/psf_provider.hpp"` style relative includes —
see §8.1 — resolve, and so a peer-directory-relative include like
`bloom_glare_effect.hpp` including `"PSFProvider/psf_provider.hpp"`
works no matter which `.cpp` file is being compiled). Every `.cpp` file
found gets appended to `sources` (the actual compilation unit list handed
to the linker below). Note headers (`.hpp`) are *never* listed as sources
here — only `.cpp` files are compiled; headers are pulled in transitively
via `#include` and the `CPPPATH` search list, same as in any C/C++
project.

This walk-based approach means **adding a new `.cpp` file anywhere under
`src/` is automatically picked up on the next build with zero SConstruct
edits** — there is no explicit file list to maintain by hand, unlike
some simpler build script templates that literally enumerate every
source file as a string.

### 4.3 Per-platform output branching

```python
if env["platform"] == "macos":
    ...
elif env["platform"] == "ios":
    ...
else:
    library = env.SharedLibrary(
        "demo/bin/lib{}{}{}".format(extension_name, env["suffix"], env["SHLIBSUFFIX"]),
        source=sources,
    )
```

`env["platform"]` is one of godot-cpp's own recognized values (`"macos"`,
`"ios"`, `"windows"`, `"linuxbsd"`, `"android"`, …), set from the
`platform=` command-line argument (or auto-detected from the host OS if
omitted — this machine auto-detects `macos`). `env["suffix"]` is
godot-cpp's own convention for a filename fragment encoding target/arch
(e.g. `.linux.template_debug.x86_64`); `env["SHLIBSUFFIX"]` is SCons's
own platform-appropriate shared-library extension (`.so` on Linux, `.dll`
on Windows). The `else` branch (everything that isn't macOS or iOS) is
the "normal" case: build one flat shared library file straight into
`demo/bin/`.

**Windows / Linux / Android in this repo have never actually been built**
— only the `else` branch's code path has ever executed for real on this
machine, since development happened exclusively on macOS. The branch is
correct by construction (it's the same pattern godot-cpp's own official
examples use), but it is untested here, worth flagging explicitly since
this document claims to be exhaustive about what has and hasn't actually
been verified.

### 4.4 The macOS branch: why a `.framework`, not a flat `.dylib`

```python
if env["platform"] == "macos":
    framework_name = "lib{}.{}.{}.framework".format(extension_name, env["platform"], env["target"])
    framework_dir = "demo/bin/{}".format(framework_name)
    framework_binary = "lib{}.{}.{}".format(extension_name, env["platform"], env["target"])
    library = env.SharedLibrary(
        "{}/{}".format(framework_dir, framework_binary),
        source=sources,
    )
```

This produces, for a debug build,
`demo/bin/libbloomglareeffect.macos.template_debug.framework/
libbloomglareeffect.macos.template_debug` — i.e. the actual Mach-O shared
library binary is placed *inside* a directory whose name ends in
`.framework`, following Apple's bundle-directory convention, rather than
sitting as a bare `.dylib` next to everything else. This isn't
decorative: Godot's macOS export/loading pipeline specifically expects
GDExtension binaries on macOS to be `.framework` bundles (the
`.gdextension` file's `macos.debug`/`macos.release` entries in §5 point
at the `.framework` *directory*, not at a raw `.dylib` file) — this is
partly a macOS code-signing/notarization convention (frameworks carry
their own `Info.plist` identifying them, which flat dylibs don't) and
partly just what Godot's own build/export tooling is written to expect
on this platform.

```python
    def write_macos_framework_plist(target, source, env):
        plist_path = str(target[0])
        os.makedirs(os.path.dirname(plist_path), exist_ok=True)
        with open(plist_path, "w", encoding="utf-8") as plist:
            plist.write("""<?xml version="1.0" encoding="UTF-8"?>
...
""".format(binary=framework_binary, name=framework_name[:-10]))

    plist = env.Command(
        "{}/Resources/Info.plist".format(framework_dir),
        [],
        write_macos_framework_plist,
    )
```

`env.Command(target, source, action)` is SCons's generic "run this
Python function (or shell command) to produce `target` from `source`"
primitive — here `source` is `[]` (empty: this file has no build-time
input dependency, it's synthesized purely from string formatting) and
`action` is a Python function SCons will call at build time, receiving
`target`/`source`/`env` as its own arguments (the closure captures
`framework_binary`/`framework_name` from the enclosing scope). The
function writes a minimal Apple `Info.plist` — the XML metadata file
every macOS bundle (app, framework, plugin) is required to carry — to
`demo/bin/libbloomglareeffect.macos.template_debug.framework/Resources/
Info.plist`. Walking the plist keys actually written:

| Key | Value here | Meaning |
| --- | --- | --- |
| `CFBundleExecutable` | `libbloomglareeffect.macos.template_debug` | The actual binary filename inside the bundle to load |
| `CFBundleIdentifier` | `org.godotengine.bloomglareeffect` | Reverse-DNS bundle ID — arbitrary here, never actually queried by anything, but required to be *present and well-formed* for the bundle to be considered valid |
| `CFBundleInfoDictionaryVersion` | `6.0` | The plist *format* version (a fixed, standard Apple constant, not this project's version) |
| `CFBundleName` | `libbloomglareeffect.macos.template_debug` (framework name minus the `.framework` suffix) | Human-readable bundle name |
| `CFBundlePackageType` | `FMWK` | The four-character bundle-type code identifying this as a Framework (as opposed to `APPL` for an application or `BNDL` for a generic bundle) |
| `CFBundleShortVersionString` / `CFBundleVersion` | `1.0.0` | Version strings — hardcoded placeholders, never bumped, since this bundle is never independently versioned/distributed outside this project |
| `CFBundleSupportedPlatforms` | `["MacOSX"]` | Declares this is a macOS (not iOS) bundle |
| `LSMinimumSystemVersion` | `10.12` | Minimum macOS version — an arbitrary conservative floor, not derived from anything this code actually requires |

None of these values are load-bearing in the sense of being *read* by
Godot's loader for any decision-making — they exist because a
`.framework` directory that's missing a syntactically valid
`Info.plist` can be rejected outright by macOS's bundle-validation layer
before Godot's own code ever gets a chance to `dlopen()` the binary
inside it. This is boilerplate satisfying the *platform's* bundle
contract, not Godot's.

```python
    plist = env.Command(...)
    ...
if env["platform"] == "macos":
    Default([library, plist])
```

Finally, `Default([library, plist])` (as opposed to just `Default
(library)` in every other platform branch) registers **both** the
compiled binary *and* the synthesized `Info.plist` as default build
targets — meaning a bare `scons` invocation (no explicit target named on
the command line) builds both. If only `library` were registered as
default, running `scons` on macOS would produce a `.framework` directory
missing its `Info.plist` unless you separately, explicitly asked SCons to
build that target too — an easy mistake to make when adding a synthesized
non-source build step like this, called out here because it's exactly
the kind of thing that silently "works on the first build, mysteriously
breaks on a clean checkout" if gotten wrong.

### 4.5 CMakeLists.txt / compile_commands.json — not part of the build

This repo also has a `CMakeLists.txt` and, after running
`scons compiledb=yes` once, a `compile_commands.json`. **Neither of these
participates in producing the actual built library.** They exist purely
so CLion (and any other `clangd`-based IDE/LSP) can index this C++
codebase for autocomplete, go-to-definition, and inline error-squiggling,
per the workflow documented in `docs/clion_gdextension_ide_setup.md`
(itself a copy of Godot's own official CLion setup guide). `scons` remains
the only thing that actually invokes the compiler and produces the
GDExtension binary — this is explicitly called out because it's a common
point of confusion: hitting CLion's "Build" button, if it's configured
naively, would try to drive the CMake project and either fail or produce
an unrelated/unused binary. The correct build command, always, is
`scons target=template_debug` (or `template_release`) run from a
terminal or wired into a CLion Custom Build Target exactly as the setup
guide describes.

---

## 5. The `.gdextension` descriptor file

`demo/bin/bloom_extension.gdextension` is the file Godot's editor/runtime
actually scans for at startup (Godot walks `res://` looking for files
with this extension the first time a project is opened, and records what
it found in `demo/.godot/extension_list.cfg` — see §9.2). It is a plain
Godot `.ini`-style config file, **not** compiled, not generated — hand-
written and hand-maintained:

```ini
[configuration]

entry_symbol = "bloomglareeffect_library_init"
compatibility_minimum = "4.3"
reloadable = true
```

- **`entry_symbol`** — the exact, case-sensitive name of the single
  exported C function (§6.4) Godot will `dlsym()`/`GetProcAddress()` for
  once it's loaded the binary. This string is the *only* link between
  this text file and the actual compiled code — if it doesn't exactly
  match the `extern "C"` function name in `register_types.cpp`, loading
  fails with a "could not find entry symbol" error and nothing else in
  this file matters.
- **`compatibility_minimum`** — the lowest Godot version this extension
  claims to support. Set to `4.3` because that's the version
  `CompositorEffect` (the base class `BloomGlareEffect` extends) was
  introduced in — declaring compatibility with anything older would be a
  lie the engine can't detect at parse time but that would immediately
  crash-or-fail at class-registration time on an actual pre-4.3 engine.
  The engine refuses to load the extension at all if the running Godot
  version is below this number.
- **`reloadable`** — when `true`, the editor is permitted to unload and
  re-`dlopen()` this binary while the editor process stays running,
  whenever it detects the underlying file has changed on disk (i.e.
  after a rebuild) — this is what makes iterative C++ development in
  Godot bearable (no full editor restart after every `scons` run). It's
  opt-in per-extension because not every native library is safe to
  unload and reload mid-process (e.g. one holding global/static state
  that doesn't get torn down cleanly in `uninitialize_*` — see §6.2).

```ini
[libraries]

macos.debug = "res://bin/libbloomglareeffect.macos.template_debug.framework"
macos.release = "res://bin/libbloomglareeffect.macos.template_release.framework"
ios.debug = "res://bin/libbloomglareeffect.ios.template_debug.xcframework"
ios.release = "res://bin/libbloomglareeffect.ios.template_release.xcframework"
windows.debug.x86_32 = "res://bin/libbloomglareeffect.windows.template_debug.x86_32.dll"
...
android.release.arm64 = "res://bin/libbloomglareeffect.android.template_release.arm64.so"
```

A lookup table: for every `<platform>.<debug-or-release>[.<arch>]`
combination Godot might be running as, which specific file (as a
`res://`-relative path, i.e. relative to the *Godot project* root —
`demo/`, not the repo root) to load. Platforms without a meaningful
single-binary/multi-arch story (Windows, Linux, Android) key by
architecture too (`x86_32`, `x86_64`, `arm64`, and on Linux even `rv64`
for RISC-V, inherited verbatim from the sibling project's template even
though nothing has ever actually been built for it here); macOS and iOS
don't need an arch suffix because their build output is a **universal**
binary/framework (multiple architectures fused into one file by the
platform toolchain — `env["platform"] == "macos"` in SConstruct doesn't
branch on `arch` at all, confirmed by the actual build log line
`Building for architecture universal on platform macos` seen every time
`scons` runs here).

Only two of these entries have ever actually been exercised on this
machine: `macos.debug` (built and loaded dozens of times throughout this
project's development) and, transitively, whatever `macos.release` would
resolve to (never built — `scons target=template_release` has not been
run even once in this repo's history). Every non-macOS entry is
unverified boilerplate copied from the sibling project's working
`.gdextension` file and adapted by name only.

```ini
[dependencies]
ios.debug = {
    "res://bin/libgodot-cpp.ios.template_debug.xcframework": ""
}
ios.release = {
    "res://bin/libgodot-cpp.ios.template_release.xcframework": ""
}
```

On every platform *except* iOS, godot-cpp is statically linked directly
into our one output binary (`env.SharedLibrary(...)` pulls in
`libgodot-cpp.<platform>.<target>.<arch>.a`, godot-cpp's own compiled
static archive, at link time — the resulting `.so`/`.dylib`/`.dll` is
fully self-contained). iOS is the one exception where godot-cpp's own
build step (`SConstruct`'s `elif env["platform"] == "ios":` branch)
produces a **static library** for *our* code rather than linking
everything into one shared object (`env.StaticLibrary(...)`, not
`SharedLibrary`) — iOS app-extension linking constraints mean godot-cpp
itself has to ship as its own separate `.xcframework` dependency that
Godot's iOS export step links in alongside ours, rather than being baked
into a single file the way it is everywhere else. This `[dependencies]`
block is what tells Godot's iOS exporter "also bundle this other
framework alongside mine." (Untested here, same as the rest of the iOS
path — inherited from the sibling project's template.)

---

## 6. register_types.hpp / register_types.cpp: the entry point

Every GDExtension needs exactly one file pair like this — it's the
*only* code the engine ever calls directly; every other class in the
extension (`BloomGlareEffect`, `PSFProvider`) is only reachable because
this file explicitly registers it.

### 6.1 register_types.hpp

```cpp
#ifndef BLOOM_GLARE_EFFECT_REGISTER_TYPES_H
#define BLOOM_GLARE_EFFECT_REGISTER_TYPES_H

#include <godot_cpp/core/class_db.hpp>

using namespace godot;

void initialize_bloomglareeffect_module(ModuleInitializationLevel p_level);
void uninitialize_bloomglareeffect_module(ModuleInitializationLevel p_level);

#endif // BLOOM_GLARE_EFFECT_REGISTER_TYPES_H
```

Nothing exotic: a standard `#ifndef`/`#define`/`#endif` include guard
(preventing double-inclusion if this header is `#include`d from more than
one translation unit — it isn't, currently, but it's free insurance), one
include (`class_db.hpp`, which transitively pulls in the
`ModuleInitializationLevel` enum type used in both declared function
signatures), and two forward declarations. `using namespace godot;` is
used here (and in every other header/source in `src/`) because every
single Godot-provided type this project touches lives inside the
`godot::` namespace, and re-qualifying every single one
(`godot::ModuleInitializationLevel`, `godot::Ref<...>`, …) throughout a
small, single-purpose extension like this buys nothing; it's a deliberate
convenience choice, not an accident — this would be reconsidered in a
much larger codebase with more risk of name collisions.

### 6.2 register_types.cpp — the initializer/terminator functions

```cpp
#include "register_types.hpp"

#include "BloomGlareEffect/bloom_glare_effect.hpp"
#include "PSFProvider/psf_provider.hpp"

#include <gdextension_interface.h>
#include <godot_cpp/core/defs.hpp>
#include <godot_cpp/godot.hpp>

using namespace godot;

void initialize_bloomglareeffect_module(ModuleInitializationLevel p_level) {
    if (p_level != MODULE_INITIALIZATION_LEVEL_SCENE) {
        return;
    }

    GDREGISTER_CLASS(PSFProvider);
    GDREGISTER_CLASS(BloomGlareEffect);
}

void uninitialize_bloomglareeffect_module(ModuleInitializationLevel p_level) {
    if (p_level != MODULE_INITIALIZATION_LEVEL_SCENE) {
        return;
    }
}
```

**Why the level-gate.** Godot doesn't initialize a GDExtension all at
once — it calls `initialize_bloomglareeffect_module` **multiple times**,
once for each `ModuleInitializationLevel` it passes through during
startup, in this fixed order:

1. `MODULE_INITIALIZATION_LEVEL_CORE` — before almost anything else
   exists; only the most fundamental engine primitives (`Object`,
   `RefCounted`, low-level containers) are available. Extensions that
   need to register brand-new *core* types (rare) hook in here.
2. `MODULE_INITIALIZATION_LEVEL_SERVERS` — server singletons
   (`RenderingServer`, `PhysicsServer3D`, etc.) now exist and are
   initialized, but the scene tree / `Resource`/`Node` type hierarchy is
   not yet fully set up.
3. `MODULE_INITIALIZATION_LEVEL_SCENE` — the full scene-level API is now
   available: `Node`, `Resource`, `Control`, and everything downstream of
   them, including `CompositorEffect` (which is itself a `Resource`
   subclass — see §8.1) and `Texture2D`. **This is the level almost every
   user-facing GDExtension class registers at**, this project included.
4. `MODULE_INITIALIZATION_LEVEL_EDITOR` — editor-only APIs (plugins,
   inspector customization, etc.) — not used by this project at all.

The function gets called once per level regardless, with `p_level`
telling you *which* pass this is — the `if (p_level !=
MODULE_INITIALIZATION_LEVEL_SCENE) { return; }` guard is what makes sure
`GDREGISTER_CLASS` only actually runs exactly once, during the SCENE
pass, and is a silent no-op during the other three calls. Registering a
`Resource`-derived class during the `CORE` pass, before `Resource` itself
is even fully defined in the type hierarchy, would be a hard error — this
is not a stylistic choice, it's a hard ordering requirement.

**`GDREGISTER_CLASS(PSFProvider)`** — a godot-cpp macro that expands to
(roughly) `ClassDB::register_class<PSFProvider>()`. This is the actual
moment a C++ class becomes "real" to the engine: it's what makes
`ClassDB.class_exists("PSFProvider")` return `true` from GDScript, what
makes `PSFProvider` appear as a creatable type in the Inspector's
resource-type dropdowns, what makes `ClassDB.instantiate("PSFProvider")`
and plain GDScript `PSFProvider.new()` both work, and what triggers the
one-time call to that class's own `_bind_methods()` (§7.2, §8.2) so its
properties/methods become introspectable. **Registration order matters
here**: `PSFProvider` is registered *before* `BloomGlareEffect`, because
`BloomGlareEffect`'s own property list references `PSFProvider` by name
(`PROPERTY_HINT_RESOURCE_TYPE, "PSFProvider"`, in §8.2) — while this
particular hint is just a string (so in practice the Inspector would
probably tolerate either order, since the hint is resolved lazily when
the Inspector actually renders it, by which point both registrations
have long since happened), registering dependencies before dependents is
the correct habit regardless.

**Why `uninitialize_bloomglareeffect_module` is empty.** This extension
holds no global/static state that would need explicit teardown — no
singletons, no caches, no manually-allocated engine-side resources kept
alive outside of normal `Ref<T>` reference counting. If it ever grew,
say, a module-level cache of baked PSF kernels shared across all
`BloomGlareEffect` instances, *this* is where that cache would get
explicitly cleared/freed, gated the same way (`if (p_level !=
MODULE_INITIALIZATION_LEVEL_SCENE) return;`), specifically because
`reloadable = true` (§5) means this function can genuinely run mid-editor-
session, and anything not cleaned up here would leak or dangle across a
hot-reload.

### 6.3 What `GDREGISTER_CLASS` / `ClassDB::register_class` actually accomplish

Concretely, "registering a class" with `ClassDB` does all of the
following, none of which happens automatically just because a C++ class
with a `GDCLASS(...)` macro exists in a compiled `.o` file:

- Adds an entry to the engine's global class table keyed by the string
  `"PSFProvider"` / `"BloomGlareEffect"` — this is the string every other
  piece of the engine (GDScript's `is`/`as` operators, the Inspector's
  "New Resource" dialog, `.tscn`/`.tres` file deserialization, `PROPERTY_
  HINT_RESOURCE_TYPE` hints) uses to find the class by name, since none
  of those consumers have (or need) a compile-time C++ type.
- Records the parent-class relationship (`PSFProvider` → `Resource`,
  `BloomGlareEffect` → `CompositorEffect` → `Resource` → `RefCounted` →
  `Object`) so `is_class()`/`is` checks and Inspector type-filtering
  (again, `PROPERTY_HINT_RESOURCE_TYPE`) work correctly.
- Triggers the one-time call to that class's `static void
  _bind_methods()` (§7.2/§8.2), which is where every property, method,
  and signal that class exposes gets individually registered.
- Registers a factory function so `ClassDB::instantiate("PSFProvider")`
  (and everything built on top of it — GDScript's `PSFProvider.new()`,
  `.tscn`/`.tres` loading, the Inspector's object-creation dropdowns) can
  actually construct one, by name, without any of those call sites
  needing to know the C++ type at compile time.

### 6.4 The low-level entry point

```cpp
extern "C" {
GDExtensionBool GDE_EXPORT bloomglareeffect_library_init(GDExtensionInterfaceGetProcAddress p_get_proc_address,
                                                        const GDExtensionClassLibraryPtr p_library,
                                                        GDExtensionInitialization *r_initialization) {
    godot::GDExtensionBinding::InitObject init_obj(p_get_proc_address, p_library, r_initialization);

    init_obj.register_initializer(initialize_bloomglareeffect_module);
    init_obj.register_terminator(uninitialize_bloomglareeffect_module);
    init_obj.set_minimum_library_initialization_level(MODULE_INITIALIZATION_LEVEL_SCENE);

    return init_obj.init();
}
}
```

This function — and *only* this function — is the literal thing named by
`entry_symbol` in the `.gdextension` file (§5) and the literal thing
Godot's C loader `dlsym()`s for. Every layer of abstraction described
elsewhere in this document (godot-cpp's C++ classes, `GDREGISTER_CLASS`,
`ClassDB`) exists *underneath* this one raw C function.

- **`extern "C" { ... }`** — wraps the function in C linkage. This
  matters because C++ compilers *name-mangle* function symbols by default
  (encoding argument types, namespace, etc. into the exported symbol
  name, e.g. `_Z27bloomglareeffect_library_init...`) so that C++'s
  function overloading can work at the linker level — but Godot's loader
  does a plain string-based `dlsym("bloomglareeffect_library_init")`
  lookup with no knowledge of C++ mangling schemes (which aren't even
  standardized across compilers). `extern "C"` disables mangling for this
  one function, so the exported symbol name is exactly the plain string
  written, matching what `entry_symbol` in the `.gdextension` file names
  verbatim.
- **`GDE_EXPORT`** — a godot-cpp-provided macro that expands to whatever
  this platform's shared-library symbol-visibility-export attribute is
  (`__declspec(dllexport)` on Windows MSVC, `__attribute__((visibility
  ("default")))` on GCC/Clang/POSIX). Without it, on platforms/build
  configurations where symbols default to hidden visibility, this
  function would exist in the compiled binary but simply not be
  *exported* — invisible to `dlsym()` from outside the library — even
  though `extern "C"` alone got the naming right.
- **Function signature, parameter by parameter:**
  - `GDExtensionInterfaceGetProcAddress p_get_proc_address` — a single
    function pointer that is itself a lookup function: "give me a
    Godot-internal function pointer by name." This one parameter is the
    entire seed from which every single godot-cpp wrapper method
    ultimately resolves its actual implementation — internally, godot-cpp
    calls this repeatedly at startup to look up hundreds of individual
    engine entry points (`object_method_bind_call`,
    `classdb_construct_object`, etc.) it needs.
  - `const GDExtensionClassLibraryPtr p_library` — an opaque handle
    identifying *this specific extension* to the engine, used internally
    whenever godot-cpp needs to tell the engine "this class/method
    belongs to *this* library" (relevant for hot-reload bookkeeping in
    particular, tying back to `reloadable = true`).
  - `GDExtensionInitialization *r_initialization` — an **output**
    parameter (the `r_` prefix is godot-cpp/Godot's own convention for
    "return via reference/pointer"): a struct this function is expected
    to *fill in* with a table of callback function pointers (the actual
    per-level init/uninit callbacks) that the engine will call later, at
    each of the four `ModuleInitializationLevel` passes described in
    §6.2. This function itself doesn't do the registration work directly
    — it registers *callbacks that will do it later*, once per level, as
    the engine's startup sequence reaches each one.
- **`godot::GDExtensionBinding::InitObject`** — a godot-cpp convenience
  wrapper that takes the three raw parameters above and, in its
  constructor, does the low-level bootstrapping needed before any other
  godot-cpp call can work at all (using `p_get_proc_address` to resolve
  the handful of engine functions godot-cpp's binding layer itself
  depends on internally). `.register_initializer(...)` /
  `.register_terminator(...)` are what actually populate the
  `r_initialization` output struct with our two functions from §6.2 as
  the per-level callbacks. `.set_minimum_library_initialization_level
  (MODULE_INITIALIZATION_LEVEL_SCENE)` is a small but meaningful
  optimization/contract: it tells the engine "don't even bother invoking
  my initializer callback for levels below SCENE" — functionally
  equivalent to (but more efficient than) the `if (p_level != ...)
  return;` guards already present inside those callbacks, since the
  engine now skips the call entirely for `CORE`/`SERVERS` rather than
  calling in and immediately no-op-returning.
- **`return init_obj.init();`** — actually performs the registration of
  the initializer/terminator/level-floor into `r_initialization` and
  returns a `GDExtensionBool` (a plain C boolean, `0` or `1`, not C++
  `bool`, since this is crossing the C ABI boundary) indicating success.
  If this returns false, Godot considers the entire extension failed to
  load and none of its classes will exist — this project has never
  observed that failure path, since `.init()` here has no way to fail
  short of the three parameters themselves being corrupt, which would
  imply a Godot engine bug, not an issue with this extension's code.

---

## 7. PSFProvider: a minimal Resource subclass

`PSFProvider` is a deliberately tiny class — it exists as a data-holding
placeholder for what will eventually be a baked point-spread-function
kernel, per the project's original scaffolding spec
(`docs/project_outline.md`, Phase 3). Right now it holds exactly one
property and one no-op method.

### 7.1 psf_provider.hpp

```cpp
#ifndef PSF_PROVIDER_H
#define PSF_PROVIDER_H

#include <godot_cpp/classes/resource.hpp>
#include <godot_cpp/classes/texture2d.hpp>

namespace godot {

    class PSFProvider : public Resource {
        GDCLASS(PSFProvider, Resource)

    private:
        Ref<Texture2D> kernel_texture;

    protected:
        static void _bind_methods();

    public:
        PSFProvider();
        ~PSFProvider();

        void set_kernel_texture(const Ref<Texture2D> &p_kernel_texture);
        Ref<Texture2D> get_kernel_texture() const;

        void bake();
    };

}

#endif // PSF_PROVIDER_H
```

**Why `Resource`, specifically, as the base class.** Godot's `Object`
type hierarchy has three broad "shapes" a custom class can take:

- `Node`-derived — something that lives *in the scene tree*, has a
  transform/parent/children (for spatial nodes), participates in
  `_process()`/`_ready()` lifecycle callbacks. `PSFProvider` is not this
  — it doesn't belong in the scene tree, it's *data*.
- `RefCounted`-derived (but not `Resource`) — a plain reference-counted
  object with no special Inspector/serialization integration. Would work
  functionally, but wouldn't be directly assignable as a `.tres` file or
  drag-and-droppable into an Inspector property slot the way a
  `Resource` is.
- `Resource`-derived — reference-counted (it *is* a `RefCounted`
  subclass, so `Ref<PSFProvider>`, not a raw pointer, is the correct way
  to hold one — see below), but additionally: serializable to/from
  `.tres`/`.res` files, edge-highlighted as a distinct, reusable,
  savable "asset" type in the Inspector, and — critically for this
  project — exactly the kind of thing `PROPERTY_HINT_RESOURCE_TYPE` (§7.2,
  §8.2) is designed to constrain an Inspector slot to accept. This is why
  `BloomGlareEffect` itself (§8) is *also* a `Resource` subclass (via
  `CompositorEffect` → `Resource`) rather than a `Node` — the whole
  Compositor/CompositorEffect system is built on resources you assign
  into slots (`WorldEnvironment.compositor`, `Compositor.
  compositor_effects`), not nodes you place in a tree.

**`Ref<Texture2D> kernel_texture` — why `Ref<T>`, not `Texture2D*`.**
Every `RefCounted`-derived Godot type (which includes every `Resource`,
transitively) uses **intrusive reference counting**: the refcount lives
*inside* the object itself (inherited from `RefCounted`), and `Ref<T>` is
a small smart-pointer wrapper whose constructor/destructor/copy-assignment
increment and decrement that count automatically, freeing the underlying
object the moment the count hits zero. Storing a raw `Texture2D*` instead
would compile and often *appear* to work, right up until the last other
`Ref<Texture2D>` pointing at the same texture goes out of scope somewhere
else in the engine, silently frees the object out from under this raw
pointer, and this class is left holding a dangling pointer with no way to
know. `Ref<T>` is the only correct way to hold a `RefCounted`-derived type
across a lifetime longer than a single function call in Godot's C++ API,
full stop — this is not a style preference.

**`kernel_texture` is `private`, not accessed directly even from within
this class's own `.cpp` file's getter/setter bodies via anything fancier
than plain assignment** — there's no lazy-loading, validation, or
side-effecting logic in `set_kernel_texture`/`get_kernel_texture` (§7.2)
today. It's a plain typed field with a plain accessor pair, which is
exactly the "no actual processing, just a data-holding property" the
original spec called for (Phase 3: *"This is just a plain data-holding
property — no processing"*).

### 7.2 psf_provider.cpp

```cpp
#include "psf_provider.hpp"

using namespace godot;

void PSFProvider::_bind_methods() {
    ClassDB::bind_method(
            D_METHOD("set_kernel_texture", "texture"),
            &PSFProvider::set_kernel_texture);
    ClassDB::bind_method(
            D_METHOD("get_kernel_texture"),
            &PSFProvider::get_kernel_texture);
    ClassDB::bind_method(
            D_METHOD("bake"),
            &PSFProvider::bake);

    ADD_PROPERTY(
            PropertyInfo(
                    Variant::OBJECT,
                    "kernel_texture",
                    PROPERTY_HINT_RESOURCE_TYPE,
                    "Texture2D"
            ),
            "set_kernel_texture",
            "get_kernel_texture");
}
```

**`static void _bind_methods()`** is not a constructor and is not called
per-instance — it's called **exactly once**, for the *class as a whole*,
at the moment `GDREGISTER_CLASS(PSFProvider)` runs (§6.3). Every property/
method any instance of this class will ever expose is declared here,
once, regardless of how many `PSFProvider` instances later get created.

**`ClassDB::bind_method(D_METHOD("set_kernel_texture", "texture"),
&PSFProvider::set_kernel_texture)`** — two things are happening:
`&PSFProvider::set_kernel_texture` is an ordinary C++ pointer-to-member-
function; `ClassDB::bind_method` wraps it in a `MethodBind` object the
engine's reflection system can call *dynamically*, by name, with
`Variant`-typed arguments marshaled in from GDScript/the Inspector/
`.tscn` deserialization/etc., converting them to the real C++ parameter
types (here, `const Ref<Texture2D> &`) and back. `D_METHOD("set_kernel_
texture", "texture")` isn't just a name string — its *first* argument is
the method's registered name (how GDScript calls it:
`psf_provider.set_kernel_texture(tex)`), and every argument *after* the
first names that method's *parameters*, purely for introspection/
documentation purposes (what shows up if you hover the method in the
editor's built-in API docs, or inspect it via `get_method_list()`) — it
has zero effect on the actual binding/dispatch mechanics, which work
purely positionally.

**`ADD_PROPERTY(PropertyInfo(Variant::OBJECT, "kernel_texture",
PROPERTY_HINT_RESOURCE_TYPE, "Texture2D"), "set_kernel_texture",
"get_kernel_texture")`** — this is the piece that actually makes
`kernel_texture` show up as a row in the Inspector at all (merely
`bind_method`-ing the getter/setter alone does *not* — you'd have two
callable-but-invisible methods with no Inspector UI). `PropertyInfo`'s
four arguments here:
- `Variant::OBJECT` — the underlying storage/wire type. Every `Ref<T>`-
  wrapped `Resource`/`Object` is represented, at the `Variant` boundary,
  as the generic `OBJECT` variant type (there's no `Variant::TEXTURE2D`
  — `Variant` only knows about ~20-something broad kinds, `OBJECT` being
  the catch-all for "any Godot object/resource").
- `"kernel_texture"` — the property's registered name (`psf_provider.
  kernel_texture = my_tex` in GDScript; the row label in the Inspector).
- `PROPERTY_HINT_RESOURCE_TYPE` — one of several dozen `PropertyHint`
  enum values that tell the Inspector/editor *how* to render an editing
  widget for an otherwise-generic `OBJECT` property. Without a hint, the
  Inspector would show a bare, unfiltered "any resource" picker.
- `"Texture2D"` — the hint's *string argument*, whose meaning depends on
  which hint was chosen; for `PROPERTY_HINT_RESOURCE_TYPE` specifically,
  it's the class name to filter the resource-picker/drag-and-drop
  acceptance to — this is what makes dragging, say, an `AudioStream`
  resource onto this Inspector slot get rejected, while dragging any
  `Texture2D`-derived resource (`CompressedTexture2D`, `ImageTexture`,
  etc. — subclasses count) is accepted.
- The trailing two string arguments to `ADD_PROPERTY` itself (outside
  the `PropertyInfo`) are the *setter* and *getter* method names —
  matched by the same string names bound just above — telling the
  property system which two already-bound methods to actually call
  when this property is read or written from anywhere (GDScript,
  Inspector, `.tres` deserialization).

```cpp
PSFProvider::PSFProvider() {
}

PSFProvider::~PSFProvider() {
}
```

Both empty. There is no manual resource acquisition in the constructor
(the `Ref<Texture2D> kernel_texture` member default-constructs to a
null/empty `Ref` automatically, per `Ref<T>`'s own default constructor —
nothing to initialize by hand) and nothing to release in the destructor
(`Ref<T>`'s own destructor already handles decrementing the refcount of
whatever it's currently holding, automatically, as part of normal C++
object teardown — this is the entire point of using `Ref<T>` over a raw
pointer, per §7.1). These two functions exist at all only because they're
declared in the header and every declared function needs *some*
definition to link; there's simply nothing project-specific for either
to do yet.

```cpp
void PSFProvider::set_kernel_texture(const Ref<Texture2D> &p_kernel_texture) {
    kernel_texture = p_kernel_texture;
}

Ref<Texture2D> PSFProvider::get_kernel_texture() const {
    return kernel_texture;
}
```

Plain field assignment / plain field return. `set_kernel_texture` takes
its parameter by `const Ref<Texture2D> &` (const reference), not by
value — passing by value would mean the caller's `Ref` gets copy-
constructed (bumping the refcount), then that copy gets copy-assigned
into `kernel_texture` (bumping it *again*, then dropping the temporary
and decrementing once) — wasteful. By-const-reference means exactly one
refcount increment happens, inside the assignment operator itself, and
none of the intermediate copies. `get_kernel_texture`, by contrast,
returns `Ref<Texture2D>` **by value**, deliberately — the caller needs
their *own* owning reference (their own independent refcount stake) to
whatever texture this returns, since Godot's `Variant`-marshaling layer
that will eventually receive this return value (when called from
GDScript, say) has no way to safely hold a reference-*to*-a-reference; a
by-value `Ref<T>` return, cheap as it is (just one atomic increment), is
the correct and idiomatic pattern here, mirrored identically in every
other getter in this codebase (`BloomGlareEffect::get_psf()`, §8.2).

```cpp
void PSFProvider::bake() {
    // TODO: normalize kernel_texture and produce a padded, centered
    // kernel buffer here (see implementation guide Part 5 S5.1).
}
```

Genuinely empty — a pure stub, exactly per the original scaffolding
spec's Phase 3 requirement (*"A stub virtual method bake() that does
nothing but [a TODO comment] ... returns an empty/null result for now"*).
Calling `bake()` today is a complete no-op; it exists purely so
`ClassDB::bind_method` above has something real to bind, making the
method visible/callable from GDScript/the Inspector *now*, ahead of its
eventual real implementation, without requiring a later signature/binding
change.

---

## 8. BloomGlareEffect: the deep dive

This is the class that actually hooks into Godot's rendering pipeline.
Everything above (§1–§7) exists to get this one class registered and
callable by the engine once per frame.

### 8.1 bloom_glare_effect.hpp

```cpp
#ifndef BLOOM_GLARE_EFFECT_H
#define BLOOM_GLARE_EFFECT_H

#include <godot_cpp/classes/compositor_effect.hpp>
#include <godot_cpp/classes/render_data.hpp>

#include "PSFProvider/psf_provider.hpp"

namespace godot {

    class BloomGlareEffect : public CompositorEffect {
        GDCLASS(BloomGlareEffect, CompositorEffect)

    private:
        Ref<PSFProvider> psf;
        float intensity = 1.0f;
        uint64_t frame_counter = 0;

    protected:
        static void _bind_methods();

    public:
        BloomGlareEffect();
        ~BloomGlareEffect();

        void set_psf(const Ref<PSFProvider> &p_psf);
        Ref<PSFProvider> get_psf() const;

        void set_intensity(float p_intensity);
        float get_intensity() const;

        void _render_callback(int32_t p_effect_callback_type, RenderData *p_render_data) override;
    };

}

#endif // BLOOM_GLARE_EFFECT_H
```

**What `CompositorEffect` is, architecturally.** Introduced in Godot
4.3, `CompositorEffect` is the modern, fully-custom post-processing hook
system for the Forward+ and Mobile renderers. It is a **different, newer
mechanism** from Godot's older, built-in `Environment.glow_*` properties
(the "stock glow" this project's demo scene toggles for comparison via
`G` — see the demo scene's own script). The old glow system is baked
directly into the renderer's C++ internals with a fixed algorithm
(mipmap-based multi-pass blur, hence "mip based bloom") you can only tune
via exposed parameters (`glow_intensity`, `glow_strength`, etc.) — you
cannot change *what it does*, only *how strong*. `CompositorEffect`, by
contrast, is a hook that hands you — as arbitrary user C++ (or GDScript,
though GDScript is far too slow for this in practice) code — the actual
GPU render targets *mid-frame*, at a point you choose, with the
`RenderingDevice` API (§8.3) fully available to read from, write to, or
completely replace them however you want, via real compute/raster
passes. This is what makes it possible to eventually implement genuinely
custom convolution-based bloom (FFT, PSF convolution) rather than being
limited to tuning the built-in blur's knobs.

**`EFFECT_CALLBACK_TYPE_POST_TRANSPARENT` and why it, specifically.**
`CompositorEffect::EffectCallbackType` has five values, corresponding to
five distinct points in the Forward+ renderer's per-frame render graph
where a `CompositorEffect` can ask to be invoked:

| Value | Fires... |
| --- | --- |
| `EFFECT_CALLBACK_TYPE_PRE_OPAQUE` | before any opaque geometry has been drawn this frame |
| `EFFECT_CALLBACK_TYPE_POST_OPAQUE` | after opaque geometry, before the sky |
| `EFFECT_CALLBACK_TYPE_POST_SKY` | after the sky pass |
| `EFFECT_CALLBACK_TYPE_PRE_TRANSPARENT` | after sky, before transparent/particle geometry |
| `EFFECT_CALLBACK_TYPE_POST_TRANSPARENT` | after *everything* — opaque, sky, and transparent geometry — has been drawn |

`BloomGlareEffect` uses `POST_TRANSPARENT` (set in the constructor, see
below) because bloom is conceptually a property of the **final,
fully-composited image** — a bright torch flame glowing is a bright
torch flame glowing whether the pixel came from opaque geometry or a
transparent particle sprite, and the eventual real bright-pass step
(§8.3, the still-`TODO` part) needs to see the complete picture,
including transparent/particle contributions, to threshold and extract
bright regions correctly. Choosing any earlier callback type would mean
this effect runs before some of the scene's actual final pixels exist
yet.

**Members**, each with a specific, narrow purpose:
- `Ref<PSFProvider> psf` — the (currently unused by `_render_callback`,
  purely data-holding-for-now) point-spread-function resource this
  effect will eventually convolve against. `Ref<PSFProvider>`, not a raw
  pointer, for the exact same reference-counting reasons as §7.1.
- `float intensity = 1.0f` — a user-tunable strength knob, exposed as an
  Inspector property (§8.2), not yet actually *read* anywhere inside
  `_render_callback` (there's nothing implemented yet for it to modulate)
  — present now so the eventual real implementation has a property
  already wired up to consume, rather than needing a later Inspector-
  visible-property-addition pass.
- `uint64_t frame_counter = 0` — purely internal bookkeeping, **not**
  exposed as a property (no entry for it in `_bind_methods()`), used
  exclusively to throttle the diagnostic log line and cycle the
  placeholder color palette (§8.3) — a `uint64_t` specifically so it
  never wraps around during any realistic play session (a `uint32_t`
  would take ~2.27 billion frames — at 144 fps, about 182 days of
  continuous, uninterrupted rendering — to overflow; `uint64_t` pushes
  that to a practically-never timescale, cheap insurance for a counter
  that only ever increments).

**`_render_callback(int32_t p_effect_callback_type, RenderData
*p_render_data) override`** — the one virtual method this whole class
exists to implement; walked in full in §8.3. Two things worth noting
about the signature itself, before getting to the body:
- `p_effect_callback_type` is passed in even though this class only ever
  registers for a single callback type (`POST_TRANSPARENT`, set once in
  the constructor and never changed) — the parameter exists because
  `CompositorEffect` is a general mechanism where, in principle, nothing
  stops a *different* subclass from wanting to react differently
  depending on which of the five callback points it's currently being
  invoked from (though that's not how `effect_callback_type` actually
  works in the base `CompositorEffect` API — it's a single fixed value
  per effect instance, not a multi-select — so in practice this
  parameter's value is always simply whatever `set_effect_callback_type`
  was last called with, and this class's `_render_callback` body
  currently ignores it entirely, correctly, since there's only ever one
  possible value it could be).
- `RenderData *p_render_data` is a **raw, non-owning pointer** — not a
  `Ref<RenderData>`. This is deliberate and load-bearing: `RenderData`
  represents transient, per-frame, engine-owned render state that is only
  valid for the duration of this single callback invocation. Storing this
  pointer anywhere and dereferencing it later (next frame, or even later
  in the same frame after control has returned to the engine) would be a
  use-after-free — the object it points to may already be gone. This
  project's implementation correctly never stores it past the end of the
  function body.

### 8.2 bloom_glare_effect.cpp — everything but `_render_callback`

```cpp
#include "bloom_glare_effect.hpp"

#include <godot_cpp/classes/rendering_device.hpp>
#include <godot_cpp/classes/rendering_server.hpp>
#include <godot_cpp/classes/render_scene_buffers.hpp>
#include <godot_cpp/classes/render_scene_buffers_rd.hpp>
#include <godot_cpp/variant/packed_color_array.hpp>
#include <godot_cpp/variant/typed_array.hpp>
#include <godot_cpp/variant/utility_functions.hpp>

using namespace godot;
```

Every one of these includes maps to a symbol actually used further down:
`RenderingDevice`/`RenderingServer` for the low-level GPU access path,
`RenderSceneBuffers`/`RenderSceneBuffersRD` for the color-texture lookup,
`PackedColorArray`/`TypedArray` for the placeholder-clear draw-list call
(§8.3), `UtilityFunctions` for the diagnostic `print()`.

```cpp
namespace {
    constexpr uint64_t LOG_EVERY_N_FRAMES = 60;

    // Loud, obviously-fake colors so the extension's on/off toggle is
    // trivially visible with zero real bloom math implemented yet. Delete
    // this once the actual bright-pass -> FFT -> convolve -> composite
    // pipeline lands and replace the clear below with the real composite.
    constexpr uint64_t PLACEHOLDER_COLOR_HOLD_FRAMES = 30;
    const Color PLACEHOLDER_PALETTE[] = {
        Color(1.0, 0.0, 0.85),  // hot pink
        Color(0.1, 1.0, 0.2),   // lime
        Color(0.1, 0.9, 1.0),   // cyan
        Color(1.0, 0.55, 0.0),  // orange
        Color(0.7, 0.1, 1.0),   // purple
    };
    constexpr int PLACEHOLDER_PALETTE_SIZE = sizeof(PLACEHOLDER_PALETTE) / sizeof(PLACEHOLDER_PALETTE[0]);
}
```

The unnamed (anonymous) `namespace { ... }` block is a standard C++ idiom
for giving everything inside it **internal linkage** — these five names
(`LOG_EVERY_N_FRAMES`, `PLACEHOLDER_COLOR_HOLD_FRAMES`,
`PLACEHOLDER_PALETTE`, `PLACEHOLDER_PALETTE_SIZE`, and the anonymous
namespace itself) are visible only within this one `.cpp` file's
compiled object file — they cannot be linked against or collide with a
same-named symbol in any other translation unit, unlike a plain
file-scope `constexpr`/`const` at namespace scope (which, in C++,
*would* still be internal-linkage by default for `const`/`constexpr`
specifically — so functionally the anonymous namespace here is slightly
redundant for these particular declarations, but it's the conventional,
readable way to visually group "private to this file" constants
regardless, and costs nothing).

`PLACEHOLDER_PALETTE_SIZE` is computed via `sizeof(array) /
sizeof(array[0])` — the classic pre-C++17-`std::size()` idiom for
"number of elements in this fixed-size C array," still commonly used
(including inside Godot's own engine source) for its simplicity and zero
dependency on any container/algorithm header.

The placeholder-color system as a whole was added in response to an
explicit request: *"make it so the gdextension just shows a random silly
image placeholder so I can test it is working with the toggle."* Before
this existed, `_render_callback` only ever logged a text line — there was
no way to visually confirm, just by looking at the running game, whether
toggling `BloomGlareEffect.enabled` on/off (bound to the `B` key in the
demo scene) was doing anything at all. This system exists purely to make
that toggle *visually* self-evident, at the cost of temporarily replacing
the entire rendered frame with a flat color while enabled — it is
explicitly a throwaway diagnostic, called out as such in the comment
directly above it, meant to be deleted the moment real bloom math lands.

```cpp
void BloomGlareEffect::_bind_methods() {
    ClassDB::bind_method(
            D_METHOD("set_psf", "psf"),
            &BloomGlareEffect::set_psf);
    ClassDB::bind_method(
            D_METHOD("get_psf"),
            &BloomGlareEffect::get_psf);

    ClassDB::bind_method(
            D_METHOD("set_intensity", "intensity"),
            &BloomGlareEffect::set_intensity);
    ClassDB::bind_method(
            D_METHOD("get_intensity"),
            &BloomGlareEffect::get_intensity);

    ADD_PROPERTY(
            PropertyInfo(
                    Variant::OBJECT,
                    "psf",
                    PROPERTY_HINT_RESOURCE_TYPE,
                    "PSFProvider"
            ),
            "set_psf",
            "get_psf");
    ADD_PROPERTY(
            PropertyInfo(
                    Variant::FLOAT,
                    "intensity"
            ),
            "set_intensity",
            "get_intensity");
}
```

Structurally identical to `PSFProvider::_bind_methods()` (§7.2) for the
`psf` property — `Variant::OBJECT` + `PROPERTY_HINT_RESOURCE_TYPE` +
`"PSFProvider"`, exactly mirroring the earlier `"Texture2D"` case, just
pointed at this project's own custom class name instead of a built-in
engine one (which works precisely *because* `PSFProvider` was registered
via `GDREGISTER_CLASS` before `BloomGlareEffect` in `register_types.cpp`,
§6.2, so the string `"PSFProvider"` resolves to a real, known class by
the time anything actually queries this hint).

The `intensity` property is the simpler case: `PropertyInfo(Variant::
FLOAT, "intensity")` — just two arguments, no hint. A bare `FLOAT`
property with no `PROPERTY_HINT_*` renders, by default, as a plain
numeric spin-box in the Inspector with no min/max/step constraint (a
hint like `PROPERTY_HINT_RANGE` with a `"0,10,0.01"`-style string
argument would be needed to get a slider with bounds — not used here
since no particular valid range has been established yet for a knob that
doesn't affect anything downstream yet anyway).

```cpp
BloomGlareEffect::BloomGlareEffect() {
    set_effect_callback_type(EFFECT_CALLBACK_TYPE_POST_TRANSPARENT);
    set_needs_motion_vectors(false);
}
```

Two calls, both to methods inherited from the generated `CompositorEffect`
wrapper class (§3.4), both configuring base-class state rather than this
class's own members:
- `set_effect_callback_type(EFFECT_CALLBACK_TYPE_POST_TRANSPARENT)` —
  discussed in full in §8.1; this is the actual call that registers
  *which* of the five render-graph points this instance wants to be
  invoked at, every time a new `BloomGlareEffect` is constructed.
- `set_needs_motion_vectors(false)` — `CompositorEffect` exposes several
  `set_needs_*` flags (`set_needs_motion_vectors`, `set_needs_normal_
  roughness`, `set_needs_separate_specular`, and resolved-color/depth
  variants) that tell the renderer, ahead of time, whether it needs to
  keep certain *additional* intermediate render targets alive and
  populated for this effect to later read from — each of these costs
  extra GPU memory and bandwidth (an entire extra full-resolution buffer)
  whether or not the effect ends up actually reading it, so the renderer
  needs to know in advance, not lazily. Motion vectors specifically are
  used for temporal effects (TAA, motion blur, temporal reprojection-
  based denoising) — this bloom effect has no temporal component (each
  frame's result, once implemented, will depend only on that same
  frame's own bright pixels, not on comparing against previous frames),
  so explicitly declaring `false` here avoids the renderer paying for a
  buffer this effect will never touch. (This is also, incidentally, the
  one call in this constructor that's arguably redundant today — `false`
  is `CompositorEffect`'s own default for this flag, so omitting the
  call entirely would currently behave identically — but making it
  explicit documents the *intent* for anyone reading this class in
  isolation, and costs nothing.)

```cpp
BloomGlareEffect::~BloomGlareEffect() {
}
```

Empty, for the same reason as `PSFProvider`'s destructor (§7.2): the one
non-trivial member, `Ref<PSFProvider> psf`, cleans itself up via its own
destructor as part of ordinary C++ object teardown; `intensity` and
`frame_counter` are plain scalars needing no cleanup at all.

```cpp
void BloomGlareEffect::set_psf(const Ref<PSFProvider> &p_psf) {
    psf = p_psf;
}

Ref<PSFProvider> BloomGlareEffect::get_psf() const {
    return psf;
}

void BloomGlareEffect::set_intensity(float p_intensity) {
    intensity = p_intensity;
}

float BloomGlareEffect::get_intensity() const {
    return intensity;
}
```

Four trivial accessors, following the exact same const-correctness/
by-reference-vs-by-value conventions walked in detail for `PSFProvider`
in §7.2 (`set_psf` takes `const Ref<PSFProvider>&`, `get_psf` returns
`Ref<PSFProvider>` by value, both getters are `const`-qualified since
neither mutates the object). `intensity`'s pair is even simpler — `float`
is a trivially-copyable scalar type, so both take/return it by plain
value with no reference-counting concerns at all.

### 8.3 bloom_glare_effect.cpp — `_render_callback`, in full

This is the one function that actually runs, every single frame, once
`BloomGlareEffect.enabled` is `true` (the `enabled` property itself is
inherited from the base `CompositorEffect` class — not redeclared or
re-bound anywhere in this project's own code — and it's the engine's
`Compositor`/renderer internals, not this class's own code, that check
`enabled` before deciding whether to invoke this callback at all; this
class's own body never re-checks it).

```cpp
void BloomGlareEffect::_render_callback(int32_t p_effect_callback_type, RenderData *p_render_data) {
    if (p_render_data == nullptr) {
        return;
    }
```

Defensive null-check on the one parameter this function actually
dereferences. Nothing in Godot's documented contract for
`_render_callback` explicitly guarantees this pointer is always non-null
for every registered `effect_callback_type` in every renderer
configuration — this project has never actually observed it be null in
practice — but a one-line early-return here is essentially free insurance
against a hard crash in the (currently unobserved) case that it ever is.

```cpp
    RenderingDevice *rendering_device = RenderingServer::get_singleton()->get_rendering_device();
    if (rendering_device == nullptr) {
        return;
    }
```

**`RenderingServer`** is Godot's top-level rendering-subsystem singleton
— there is exactly one, for the lifetime of the running engine process,
accessed globally via `::get_singleton()` (a static accessor pattern used
throughout Godot for every one of its handful of true engine-wide
singletons — `RenderingServer`, `PhysicsServer3D`, `Input`, etc.).
**`RenderingDevice`** is Godot 4's low-level, cross-platform GPU
abstraction layer — a thin wrapper unifying Vulkan (Windows/Linux/
Android/macOS-via-MoltenVK-historically), Metal (macOS/iOS, as confirmed
directly by this project's own build/run logs: *`Metal 3.2 - Forward+ -
Using Device #0: Apple - Apple M1 Pro`*), and D3D12, exposing concepts
like textures, buffers, shaders, framebuffers, and draw/compute lists in
one common API regardless of which of those three backends is actually
running underneath. **The null-check here is not merely defensive — it's
load-bearing correctness**: Godot's older *Compatibility* rendering
method (the GLES3-based renderer, used as a fallback on lower-end
hardware or when explicitly selected) has **no `RenderingDevice` at all**
— `get_rendering_device()` genuinely returns `nullptr` under that
renderer, by design, since GLES3 doesn't work the way Vulkan/Metal/D3D12
do. This is precisely why `docs/project_outline.md`'s original spec
calls out *"Renderer: Forward+ ... the Compositor feature does not work
under the Compatibility/GLES3 renderer"* — this null-check is the actual
code-level manifestation of that constraint: under Compatibility, this
entire effect silently becomes a no-op (falls through to `return;`
immediately) rather than crashing.

```cpp
    RenderSceneBuffersRD *scene_buffers = Object::cast_to<RenderSceneBuffersRD>(
            p_render_data->get_render_scene_buffers().ptr());
    if (scene_buffers == nullptr) {
        return;
    }
```

`p_render_data->get_render_scene_buffers()` returns `Ref<
RenderSceneBuffers>` — the **base**, renderer-agnostic type representing
"the collection of intermediate render targets (color, depth, velocity,
…) for whatever is currently being rendered." `RenderSceneBuffersRD` is
the **Forward+/Mobile-specific concrete subtype** that additionally
exposes `RenderingDevice`-level texture access (`get_color_texture()`,
used two lines later) — the base `RenderSceneBuffers` type intentionally
does *not* expose this, since a hypothetical different renderer backend
could in principle return a differently-shaped concrete subtype with a
completely different internal texture representation. `Object::cast_to
<RenderSceneBuffersRD>(...)` performs a **safe downcast**: internally, it
walks Godot's own class-hierarchy metadata (the same `ClassDB` machinery
from §6.3) checking whether the actual runtime object's class is
`RenderSceneBuffersRD` or a subclass of it, returning `nullptr` on
mismatch rather than the undefined behavior a raw C++ `static_cast` to an
unrelated type would produce, or the thrown exception a C++
`dynamic_cast` would produce (Godot avoids C++ RTTI/`dynamic_cast`
project-wide, largely for portability/binary-size/performance reasons
across the platforms it targets — `Object::cast_to` is its own hand-
rolled equivalent, built on class-tag metadata every `Object`-derived
type already carries). `.ptr()` is needed purely because `cast_to`
operates on raw pointers, not `Ref<T>` smart pointers — `Ref<T>::ptr()`
is the explicit "give me the raw pointer this Ref wraps, without
transferring/duplicating ownership" escape hatch.

```cpp
    RID color_rid = scene_buffers->get_color_texture();
```

**What an `RID` is.** Short for "Resource ID" — an opaque, cheap-to-copy,
generation-checked integer handle Godot uses pervasively as the *primary*
way to reference engine-internal (usually GPU-side) resources, in
preference to raw pointers. The "generation-checked" part matters: unlike
a raw pointer, which silently becomes a dangling reference to freed
memory if the underlying object goes away, an `RID` whose underlying
object has been freed simply becomes an *invalid* RID that safely fails
lookups rather than causing undefined behavior — a much harder failure
mode to accidentally trigger. **What "the color texture" specifically
is:** the current frame's accumulated HDR (high-dynamic-range, meaning
pixel values aren't yet clamped to the `[0,1]` displayable range) linear
color buffer, as it stands at the exact moment this callback fires —
given `POST_TRANSPARENT` (§8.1), that means *after* opaque geometry, sky,
and transparent/particle geometry have all been composited into it, but
*before* tonemapping (the step that compresses HDR values down into
displayable range — this project's demo scene sets `Environment.
tonemap_mode = TONE_MAPPER_FILMIC`, but that tonemap step happens
*after* this callback, further down the render graph) and before final
UI/2D-canvas compositing. This is the texture the eventual real bloom
implementation is meant to read bright pixels from, convolve, and
composite back into — and it's the exact same texture the current
placeholder implementation (below) overwrites entirely with a flat
color, which is *why* the placeholder makes the whole screen flash: it's
clobbering literally the only color data that would otherwise reach the
display for this frame.

```cpp
    frame_counter++;
    if (frame_counter % LOG_EVERY_N_FRAMES == 0) {
        UtilityFunctions::print("BloomGlareEffect render callback fired, frame ", frame_counter);
    }
```

`frame_counter` increments unconditionally, every single time this
callback fires (i.e. every rendered frame, while enabled) — it is **not**
reset when the effect is toggled off and back on, and is **not** a
wall-clock/time-based counter, purely a call count. The modulo check
means the diagnostic print only actually fires once every 60 calls —
at a typical 60 fps this reads, in practice, as "about once per second,"
but that's an emergent property of typical frame rates, not something
this code measures or relies on directly; at 30fps it would print about
every 2 seconds, at 144fps about every 0.4 seconds. **`UtilityFunctions::
print`** is godot-cpp's binding to Godot's global `print()` — the
GDExtension-C++-side equivalent of GDScript's built-in `print()`
function, writing to the same Output panel / stdout GDScript's `print()`
would. It's a variadic-style call (godot-cpp overloads it for various
argument counts) that stringifies and concatenates each argument — here,
a string literal and a `uint64_t` — with no explicit `String::format` or
manual concatenation needed.

```cpp
    // TODO: bright-pass threshold extraction -> forward FFT (Stockham,
    // horizontal then vertical) -> complex multiply against the baked
    // PSFProvider kernel FFT -> inverse FFT -> composite back onto
    // color_rid. See docs/project_outline.md and docs/Glare-bloom-1995.pdf.
```

This comment is the single most load-bearing sentence in the entire
codebase in terms of describing *intent* versus *current reality* — it
is the literal, unimplemented algorithm this whole GDExtension exists to
eventually house, and it is currently **100% aspirational**. Unpacking
each stage it names, conceptually (none of this code exists yet):
1. **Bright-pass threshold extraction** — scan `color_rid` and produce a
   new buffer containing only pixels above some brightness threshold
   (everything else zeroed), isolating the "bloom sources" (torch flames,
   sun disk, specular highlights) from the rest of the image.
2. **Forward FFT (Stockham, horizontal then vertical)** — transform that
   bright-pass buffer into the frequency domain. "Stockham" refers to a
   specific, GPU-friendly, in-place-avoiding variant of the Fast Fourier
   Transform algorithm particularly well-suited to compute-shader
   implementations; "horizontal then vertical" describes the standard
   *separable* 2D-FFT approach (a full 2D FFT is computed as a 1D FFT
   along every row, followed by a 1D FFT along every column of the
   result, rather than one monolithic 2D pass).
3. **Complex multiply against the baked `PSFProvider` kernel FFT** — this
   is the mathematical heart of *convolution*-based bloom, and the whole
   reason this approach exists rather than reusing Godot's cheaper
   built-in mipmap-blur glow: convolving an image with an arbitrary
   kernel (point-spread function) in the spatial domain is
   computationally expensive for large kernels, but the *convolution
   theorem* says that convolution in the spatial domain is equivalent to
   simple, cheap pointwise *complex multiplication* in the frequency
   domain — hence transforming both the image and the kernel into
   frequency space first. `PSFProvider::bake()` (§7.3, still itself a
   stub) is where that kernel-side FFT would eventually need to be
   precomputed and cached, ahead of time, rather than recomputed every
   frame.
4. **Inverse FFT** — transform the multiplied result back from frequency
   space into a normal spatial-domain image — the actual blurred/
   glare-streaked bloom buffer.
5. **Composite back onto `color_rid`** — additively blend that bloom
   buffer back onto the original scene color, producing the final
   bloomed image.

None of steps 1–5 exist in this codebase today. What follows immediately
after this comment, in the actual compiled code, is *only* the
placeholder diagnostic described next — not a partial or simplified
version of the real pipeline.

```cpp
    //
    // Until that lands, flash a silly placeholder color across the whole
    // frame so it's obvious at a glance whether this effect is enabled.
    // texture_clear() can't be used here: the scene color attachment isn't
    // created with TEXTURE_USAGE_CAN_COPY_TO_BIT, so it's rejected. Clearing
    // via a one-shot framebuffer draw list works regardless of usage bits.
    int palette_index = static_cast<int>((frame_counter / PLACEHOLDER_COLOR_HOLD_FRAMES) % PLACEHOLDER_PALETTE_SIZE);
    uint32_t view_count = scene_buffers->get_view_count();
```

`palette_index` — integer arithmetic walked concretely: with
`PLACEHOLDER_COLOR_HOLD_FRAMES = 30` and a 5-entry palette, at
`frame_counter = 0..29` the division `frame_counter / 30` is `0`
(integer division truncates), so `0 % 5 = 0` → the first color (hot
pink) holds for those 30 frames; at `frame_counter = 30..59`, `30/30 = 1`
→ `1 % 5 = 1` → the second color (lime); this continues, cycling back to
hot pink again once the division result reaches `5` (at `frame_counter =
150`), and repeating indefinitely for as long as the effect stays
enabled. At a typical 60fps this is a new color roughly every half
second — deliberately fast enough to be unmistakably *animated* (so it
can't be mistaken for a static rendering bug) without being so fast it's
just a flickering blur.

`view_count = scene_buffers->get_view_count()` — the number of distinct
"views" (camera perspectives) being rendered this frame; `1` for a normal
desktop/mobile monoscopic camera, `2` for stereoscopic VR (one per eye).
Queried explicitly here — rather than hardcoding `1` — so the placeholder
clear (and, eventually, the real effect) correctly covers *both* eyes in
a VR context, even though this has only ever actually been tested with
`view_count == 1` on this development machine's desktop, non-VR setup.

```cpp
    TypedArray<RID> fb_textures;
    fb_textures.push_back(color_rid);
    RID framebuffer = rendering_device->framebuffer_create(fb_textures, -1, view_count);
```

**This block exists specifically because a simpler, more obvious approach
failed.** The first implementation of this placeholder used
`RenderingDevice::texture_clear(color_rid, color, 0, 1, 0, view_count)`
directly — a one-line call that, per its name, should simply fill a
texture with a solid color. It failed at runtime with: *`ERROR: Source
texture requires the RenderingDevice.TEXTURE_USAGE_CAN_COPY_TO_BIT to be
set to be cleared.`* This is a real, documented constraint of modern
explicit graphics APIs (Vulkan in particular, which `RenderingDevice`
wraps on this platform via Metal, itself modeled closely on the same
usage-flag philosophy): every texture, at creation time, must declare
up-front the full set of ways it will ever be used (sampled from,
rendered into as a color attachment, used as a copy source/destination,
used in a compute shader as storage, …), and the driver is then free to
reject — or the validation layer is free to flag — any operation
attempted against a *usage bit that texture wasn't created with*, partly
for performance (drivers can make layout/memory decisions up front
knowing the full intended usage) and partly for correctness/validation.
The scene's internal color attachment (`color_rid`) is created by
Godot's own renderer internals with exactly the usage bits *it* needs
(render-attachment, sample-source, and a few others for post-processing
passes) — and evidently, on this Godot version/renderer, **not**
`TEXTURE_USAGE_CAN_COPY_TO_BIT`, since it's never meant to be the
*destination* of a raw memory-copy-style clear the way `texture_clear`
performs it. This project's own code cannot retroactively add a missing
usage bit to a texture it didn't create — the fix had to be a different
*technique* entirely, not a flag flip.

The technique that does work — and is, not coincidentally, exactly what
a real rendering pass (the eventual bright-pass/composite steps) would
also need to do to write into this same texture — is to treat
`color_rid` as a genuine **render-attachment** and clear it via a real,
if trivial, render pass, rather than a raw memory-clear operation:

- **`TypedArray<RID> fb_textures; fb_textures.push_back(color_rid);`** —
  builds a one-element array containing just the color texture. (The
  `TypedArray<RID>` construction/`push_back` usage here relies on
  `TypedArray<T>` inheriting `Array`'s `push_back` method, per §1's note
  that godot-cpp's `TypedArray` is a thin, type-tagged wrapper around the
  same dynamic `Array` container GDScript itself uses.)
- **`rendering_device->framebuffer_create(fb_textures, -1, view_count)`**
  — creates a `RenderingDevice`-level **framebuffer** object: a
  lightweight binding that says "these textures, taken together, form a
  renderable target set" — directly analogous to a Vulkan `VkFramebuffer`
  or an OpenGL FBO (Frame Buffer Object). The second argument, `-1` for
  `p_validate_with_format`, means "don't validate this framebuffer's
  texture formats against a separately pre-declared framebuffer format
  object" (a stricter, more upfront-declarative alternative API this
  code doesn't use) — `-1` opts into simpler, more permissive, inferred-
  from-the-textures-themselves validation. The third argument threads the
  same `view_count` queried above through, so a stereoscopic framebuffer
  is created correctly if this is ever run under VR.

```cpp
    if (framebuffer.is_valid()) {
        PackedColorArray clear_colors;
        clear_colors.push_back(PLACEHOLDER_PALETTE[palette_index]);
        int64_t draw_list = rendering_device->draw_list_begin(
                framebuffer, RenderingDevice::DRAW_CLEAR_COLOR_ALL, clear_colors);
        if (draw_list != 0) {
            rendering_device->draw_list_end();
        }
        rendering_device->free_rid(framebuffer);
    }
}
```

- **`framebuffer.is_valid()`** — `RID`'s own validity check (does this
  handle actually refer to a live object, as opposed to the null/
  default-constructed `RID` that would result if `framebuffer_create`
  failed). Guards the entire rest of the block; if framebuffer creation
  somehow failed, this frame's placeholder clear is silently skipped
  (the frame renders normally, un-flashed, for that one frame) rather
  than crashing on a subsequent call against an invalid handle.
- **`PackedColorArray clear_colors; clear_colors.push_back(...)`** — one
  clear color per bound color attachment (there's exactly one, `color_
  rid`, so exactly one entry); `PackedColorArray` is Godot's memory-
  compact, C-array-backed container specialization for `Color` (as
  opposed to a generic boxed `Array` of `Variant`s), the conventional
  choice whenever an API specifically expects a homogeneously-typed
  array of a known Variant-compatible type.
- **`rendering_device->draw_list_begin(framebuffer, DRAW_CLEAR_COLOR_ALL,
  clear_colors)`** — opens a **draw list**: `RenderingDevice`'s version of
  a Vulkan command buffer / recorded render-pass scope — everything
  between `draw_list_begin` and `draw_list_end` is a single logical
  render pass against the given framebuffer. `DRAW_CLEAR_COLOR_ALL` is a
  `DrawFlags` bitmask value (`255`, per the header — the bitwise-OR of
  `DRAW_CLEAR_COLOR_0` through `DRAW_CLEAR_COLOR_7`, i.e. "clear every
  bound color attachment slot, up to the maximum of 8 a framebuffer could
  have") specifying the *load operation* for this pass's color
  attachment(s): rather than preserving (loading) whatever was
  previously in the texture, or leaving it explicitly undefined, this
  flag tells the GPU "the very first thing this pass does, before any
  draw calls, is clear every bound color attachment to its corresponding
  entry in `clear_colors`." Since this pass records *zero* actual draw
  calls (nothing is drawn between begin and end — no geometry, no full-
  screen triangle, nothing), **the clear-on-load *is* the entire visible
  effect of this render pass** — a render pass containing nothing but a
  load-time clear is exactly how one "fills a render-attachment texture
  with a solid color" using this style of explicit-API render pass,
  which is precisely why this technique sidesteps the earlier
  `texture_clear()` usage-bit rejection: this operation is a *color-
  attachment* operation, which the texture's actual usage bits *do*
  support (it's rendered into by the main scene pass this exact same
  way, every frame, by construction), not a *copy-destination*
  operation, which they don't. Deliberately, `DRAW_CLEAR_DEPTH`/
  `DRAW_CLEAR_STENCIL` are **not** included in the flag — there is no
  depth/stencil attachment bound to this single-color-texture
  framebuffer at all, so setting those flags would be meaningless (and
  potentially themselves invalid) here.
- **`if (draw_list != 0) { rendering_device->draw_list_end(); }`** —
  `draw_list_begin` returns an opaque `int64_t` handle to the just-opened
  draw list (not an `RID` — draw lists are ephemeral, single-frame,
  single-pass handles, a different kind of identifier than the
  longer-lived resource `RID`s used elsewhere); `0` is treated here as
  the "invalid/failed" sentinel value (consistent with the broader Godot-
  internal convention, referenced in §6.2's discussion of `ID`-style
  handles, that `0` denotes "no valid ID" while real IDs start from `1`).
  `draw_list_end()` closes and actually submits the recorded pass — if
  `draw_list_begin` failed, this is correctly skipped rather than calling
  `draw_list_end()` against a list that was never successfully opened.
- **`rendering_device->free_rid(framebuffer)`** — **this is not optional
  cleanup, it is a mandatory anti-leak measure.** Unlike `Ref<T>`-managed
  `Resource`/`RefCounted` objects (§7.1), `RenderingDevice`-level objects
  created via `*_create()` calls (`framebuffer_create`, `texture_create`,
  etc.) are **not** automatically reference-counted or garbage-collected
  — they are raw handles the calling code explicitly owns and must
  explicitly free via `free_rid()` once no longer needed, exactly like a
  raw `malloc`/`free` pairing, or a Vulkan object created via `vkCreate*`
  needing an explicit matching `vkDestroy*` call. Because a brand-new
  framebuffer is created fresh **every single frame** this callback runs
  (there is no caching of the framebuffer object across frames — every
  invocation calls `framebuffer_create` again from scratch), skipping
  this `free_rid` call would leak one framebuffer object, forever, every
  single frame, for as long as the effect stayed enabled — at 60fps,
  3600 leaked framebuffer objects per minute. The comment-worthy design
  choice this whole block represents (create fresh, use once, free
  immediately, every frame, rather than create-once-and-cache) is
  discussed next.

**Why recreate the framebuffer every frame instead of caching it.** A
more "optimized" version of this code might create the framebuffer once
(say, in the constructor, or lazily on first use) and reuse the same
`RID` every subsequent frame, avoiding the create/free churn entirely.
This was deliberately *not* done, for one concrete reason: `color_rid` —
the texture this framebuffer wraps — is **not guaranteed stable across
frames**. `RenderSceneBuffersRD`'s internal textures can legitimately be
resized or entirely recreated between frames (a window resize, a
viewport resolution change, a change to render scaling settings, or even
just Godot's own internal buffer-recycling behavior) — a framebuffer
object created against a *specific* `RID` becomes invalid, or worse,
silently wrong (bound to a texture that's been freed and whose `RID` slot
has since been reused for something else entirely — recall the
generation-checking discussion in the `RID` explanation above, which
specifically protects against *that* class of bug, but a cached-and-
never-revalidated `RID` comparison could still miss a legitimate,
same-generation resize), if that assumption is violated without explicit
invalidation logic to detect and rebuild it. For a temporary, soon-to-be-
deleted placeholder, the correct engineering tradeoff was "pay a small,
real per-frame cost (one `framebuffer_create`/`free_rid` pair, both cheap
`RenderingDevice`-internal bookkeeping operations, not GPU memory
allocations of meaningful size) in exchange for zero cache-invalidation
logic to get subtly wrong" — not a decision that would necessarily
survive into the real, performance-sensitive bloom implementation, but
the right one for code whose entire purpose is to be deleted soon.

---

## 9. How I verified any of this actually works

Every claim in this document about behavior (not just intent) was
checked, not assumed, over the course of building this out — Godot
provides enough command-line/scripting surface to do this without ever
opening the interactive editor GUI:

### 9.1 Build verification

`scons target=template_debug -j8`, run after every single source change
described above, checked for a clean exit and the absence of any
`error:`/`warning:` lines in the compiler output. This alone catches
syntax errors, type errors, and missing includes, but proves nothing
about runtime behavior.

### 9.2 Headless load/registration verification

```sh
/Applications/Godot.app/Contents/MacOS/Godot --headless --path demo --script verify.gd
```

where `verify.gd` was a throwaway `extends SceneTree` script calling
`ClassDB.class_exists("BloomGlareEffect")`, `ClassDB.class_exists
("PSFProvider")`, and `ClassDB.instantiate("BloomGlareEffect")` — this
confirmed the `.gdextension` file was discovered, the binary loaded
successfully, `entry_symbol` resolved, both classes actually registered
(§6.3), and instantiation actually succeeds, all without ever needing a
visible window or the interactive editor. One genuine gotcha hit along
the way: this only works *after* the project has been opened/scanned at
least once (`--headless --editor --quit-after N`), because extension
discovery is recorded into `demo/.godot/extension_list.cfg` (§5) during
that scan — running the verification script against a completely fresh
checkout with no `.godot/` cache yet present reports both classes as
*not* existing, which is a project-cache-staleness issue, not an
extension bug, and was diagnosed as such by inspecting
`extension_list.cfg`'s actual contents directly.

### 9.3 Visual/behavioral verification

For anything claiming an actual visual result (the render callback firing
periodically, the placeholder color flash working, the eventual bloom
effect being visible at all), a non-headless run was used, driving a
`SceneTree`-extending script that instantiates `main.tscn`, advances
several `process_frame` signals, then captures
`root.get_texture().get_image().save_png(...)` to a PNG on disk — which
was then directly read/viewed as an image to visually confirm output
(rather than trusting log output alone). This is how, concretely, the
`texture_clear()` usage-bit failure (§8.3) was actually caught (the
console `ERROR:` output was the first signal) and how the subsequent
framebuffer/draw-list fix was confirmed *actually* produces a solid-color
frame (rather than merely "doesn't error") — by looking at the resulting
PNG.

---

## 10. What is genuinely not implemented

Stated plainly, for the record, so nothing in the exhaustiveness above is
mistaken for more completeness than exists:

- **No bright-pass threshold extraction.** Nothing in this codebase reads
  `color_rid`'s actual pixel values at all, let alone thresholds them.
- **No FFT of any kind**, forward or inverse, Stockham or otherwise.
- **No complex multiply / Hadamard product** against any kernel.
- **`PSFProvider::bake()` does nothing** — no kernel normalization, no
  padding/centering, no FFT of the kernel.
- **No actual convolution occurs anywhere in this codebase.**
- **The current visible behavior of `BloomGlareEffect` when enabled is a
  full-frame solid-color flash that completely replaces, rather than
  modifies, the real scene** — it is explicitly a toggle/pipeline-
  liveness test, not a preview or approximation of the eventual real
  effect.
- **Windows, Linux, and Android build/load paths are unverified** — only
  macOS (Forward+, Metal backend) has ever actually been built and run.
- **`scons target=template_release` has never been run** — only debug
  builds exist/have been tested.
- **iOS's static-library + separate-`.xcframework`-dependency path is
  unverified.**
- **VR/multiview (`view_count > 1`) is unverified** — the code paths that
  account for it (`get_view_count()`, threading `view_count` through
  `framebuffer_create`) were written correctly-by-inspection against the
  API, not tested against an actual stereo render target.

---

## 11. Glossary

- **GDExtension** — Godot 4's native-code plugin mechanism: a shared
  library loaded at runtime via a stable C ABI, requiring no engine
  recompilation. See §1.
- **godot-cpp** — the official C++ binding library that wraps
  GDExtension's raw C ABI in ergonomic C++ classes, code-generated from
  a specific Godot version's `extension_api.json`. See §3.
- **`RID`** (Resource ID) — an opaque, generation-checked handle Godot
  uses to reference internal (often GPU-side) resources in preference to
  raw pointers. See §8.3.
- **`Ref<T>`** — an intrusive reference-counting smart pointer for any
  `RefCounted`-derived Godot type (which includes every `Resource`). See
  §7.1.
- **`ClassDB`** — Godot's runtime class registry/reflection system;
  `ClassDB::register_class<T>()` (invoked via the `GDREGISTER_CLASS`
  macro) is what makes a C++ class exist, by name, to the rest of the
  engine. See §6.3.
- **`_bind_methods()`** — the once-per-class static function where every
  property/method a Godot-facing class exposes gets registered. See
  §7.2.
- **`RenderingDevice`** — Godot 4's low-level, cross-platform (Vulkan/
  Metal/D3D12) GPU abstraction layer. See §8.3.
- **`CompositorEffect`** — the Godot 4.3+ base class for fully custom,
  user-supplied render-pipeline hooks, as distinct from the older built-
  in `Environment.glow_*` system. See §8.1.
- **Draw list** — `RenderingDevice`'s equivalent of a recorded render-
  pass / command-buffer scope, opened with `draw_list_begin` and closed
  with `draw_list_end`. See §8.3.
- **Framebuffer** (RenderingDevice sense) — a lightweight binding of one
  or more textures for use as render-pass attachments, analogous to a
  Vulkan `VkFramebuffer`/GL FBO. See §8.3.
- **Texture usage bits** — declarative, creation-time flags on a
  `RenderingDevice` texture restricting which later operations
  (sampling, copy-source, copy-destination, storage, …) are legal
  against it. See §8.3.
- **Convolution theorem** — the mathematical fact that convolution in
  the spatial domain equals pointwise multiplication in the frequency
  domain, which is *why* an FFT-based approach to PSF-convolution bloom
  is computationally tractable at all for large kernels. See §8.3.
- **`git submodule`** — a pointer, recorded as a special tree entry, to
  an exact commit in another repository, resolved via `.gitmodules`. See
  §3.1.
