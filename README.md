# Concordia

Concordia is a C library for applications that load packages: plugins and
content-only mods. A package is a directory with a manifest, `concordia.json`,
that lists every other file by its SHA-256, under one Ed25519 signature. An
application adds packages to a catalog, and Concordia says of each one it
refuses why.

It seals packages, verifies them into a catalog, plans the load order of the
packages the user enabled, proposes a changed profile when that does not hold,
starts their plugins through Proteus, chains their hooks and computes patched
data with its history.

Linux only, with GCC or Clang.

## Quickstart

After [building](#dependencies-and-build), make a signing key, which is 32 random
bytes that only you can read, and a package:

```sh
(umask 077 && head -c 32 /dev/urandom > author.seed)
mkdir -p packages/hello
echo '{"concordia": 1, "id": "com.me.hello", "name": "Hello", "version": "1.0.0"}' \
  > packages/hello/concordia.json
echo 'Hello' > packages/hello/greeting.txt
```

Seal it, then list the directory with the public half of the key and the
identifiers you let that key sign:

```sh
build/concordia/concordia_seal packages/hello author.seed
build/concordia/concordia_list_packages_example packages \
  "$(build/concordia/concordia_seal --public-key author.seed)" "com.me.*"
```

It prints `com.me.hello 1.0.0`. Change a byte of `greeting.txt` and run the
second command again: it says why the package was rejected.

## Using it

`examples/c_application.c` is a whole application: it seals packages, takes a
proposal, starts two plugins, reads the patched data, records a tweak and
overrides a clash. `examples/c_magic_plugin.c` owns a hook point, reads a value
and serves the application; `examples/c_fire_plugin.c` hooks it. The tests run
it.

The application creates the Echo and Proteus runtimes and the loader, and
destroys them after `concordia_session_stop`. To call into a plugin, require its
interface on the loader, as optional, before the session starts, and bind it on
`concordia_session_plugin_get` afterwards.

```c
ConcordiaTrust    trust   = {&signer, 1U, FALSE};
ConcordiaCatalog *catalog = concordia_catalog_create(&arena);
NexusError       *error   = concordia_catalog_directory_add(catalog, &directory, &trust);
```

The error is for what stops the whole call, such as an unreadable directory. A
problem with one package is an issue in `concordia_catalog_issues_get`, and the
others are added.

The user's own unsealed packages, which hold data and no binary, need no
signature. `concordia_package_local_create` writes an empty one, and
`concordia_catalog_package_reload` reads it again after it changed:

```c
NexusError *created  = concordia_package_local_create(&directory, "com.me.tweaks");
NexusError *added    = concordia_catalog_local_add(catalog, &local_packages);
NexusError *reloaded = concordia_catalog_package_reload(catalog, "com.me.tweaks");
```

Local packages are ordered like any other. A new one requires nothing, so only
the bytes of its identifier order it against mods it has no tie to;
`COK_ORDER_AFTER` puts it after one. Its
changes go in `patches/local.json`, through `concordia_patch_append`.

An application's base data goes in with `concordia_catalog_memory_add`, from a
manifest and a patch file it holds in memory.

A profile says which packages the user enabled, and a plan says which of them
load and in what order:

```c
ConcordiaProfile profile = {0};
concordia_profile_enable(&arena, &profile, "com.me.hello", NULL);
const ConcordiaPlan *plan = concordia_plan_compute(&arena, catalog, &profile);
```

`plan->order` holds catalog indices, first to load first, and `plan->issues`
says why each other enabled package was left out. Of two packages that clash, the
one enabled later is left out, until an enabled package resolves the clash; a
package that lost one comes back when what it lost to is left out after all. A
provided name must not be a package's identifier: its provider is left out when
that package is installed, unless both are enabled and the package was enabled
later.

A name that several packages provide may be exclusive: a provider says so, or
any package lists it under `exclusive` without providing it. An application
declares its own names that way in the manifest it gives
`concordia_catalog_memory_add`. The user picks the provider, and a chosen one
that cannot load is not replaced by another.
`concordia_plan_packages_example` takes the arguments of the listing example,
then the identifiers to enable.

A user can override an issue. It is then still reported, with `is_overridden`,
and `concordia_profile_write` and `_read` keep the choice. An application that
forbids an override leaves it out of the profile it passes on. Every forced
order in effect is reported too:

```c
ConcordiaOverride override;
if (concordia_issue_override_get(&plan->issues.items[0], &override)) {
  concordia_profile_override_add(&arena, &profile, &override);
}
NexusError *saved = concordia_profile_write(&path, &profile);
```

No override silences a trust or interface check.

A proposal is a changed profile under which every enabled package loads. It
applies nothing: print its changes, each as the sentence of
`concordia_change_format`, and use its profile if the user accepts them.

```c
const ConcordiaProposal *proposal = concordia_proposal_compute(&arena, catalog, &profile, NULL);
if (proposal->status == CPS_PROPOSED) {
  profile = proposal->profile;
}
```

It enables packages and chooses versions, providers and resolvers, keeping what
is enabled before it prefers newer versions. It disables a package or adds an
override only when `ConcordiaProposalOptions.allowed` says so. When no profile
holds, the status is `CPS_IMPOSSIBLE` and `proposal->issues` says why; when the
step limit is reached first, it is `CPS_GAVE_UP`.
`concordia_propose_packages_example` takes the arguments of the listing example,
then the identifiers to enable, and prints a proposal's changes and then the
order its profile loads in.

A session starts the planned plugins through a Proteus loader that the
application created and offered its interfaces on:

```c
ConcordiaSession *session = NULL;
NexusError *started = concordia_session_start(catalog, plan, loader, &journal, &session);
PPlugin *plugin = concordia_session_plugin_get(session, "com.me.magic");
NexusError *stopped = concordia_session_stop(session);
```

A plugin that fails is an issue in `concordia_session_issues_get` and the rest
load. A binary is admitted only if the image the loader reads has the hash the
package was verified with, so a file changed since it was added fails to load
until the package is reloaded. A plugin that requires `concordia.values` reads patched values through it
once every plugin has started, and gets NULL while it loads. A number's `real` is
always set; its `integer` only when it is written without fraction or exponent. Stopping the session
withdraws `concordia.values` and `concordia.hooks` from the loader, which
runs one session at a time: a start on a loader that already offers either is
refused with `CONCORDIA_LIBRARY_LOADER_TAKEN`. A plugin of
your own that still holds one gets NULL or FALSE through it, for as long as the
catalog's arena lives.

A plugin extends another through `concordia.hooks`. The owner lists a hook point
under `declares` in its manifest and declares it, with its own function, while it
loads; it calls the point through `point_get`. A plugin that requires or uses the
owner lists the point under `hooks` and adds its function with `hook_add`, which
gives it the next link to call. A point declared twice or not listed, and a hook
that is refused, are warnings in the session's issues, and the second declarer of
a point gets no chain. A plugin later in load order is called first. A
hook marked `"replaces": true` does not call the next link; of two on one point
the later wins, and the session warns, naming both.

If the process dies
while a plugin starts, `concordia_journal_read` names it on the next run. A
package with a binary is sealed with `concordia_seal`, which records what the
binary declares; the binary must record the package's identifier and version.
`concordia.h` describes the package format and every function. What Concordia
itself refuses comes back as a `GLOBAL_CONCORDIA_LIBRARY_*` error.

## Patched data

The planned packages' patch files add and remove records and set, add to,
multiply and remove their fields, in the order of the plan. Every step on a
field is kept, so a tool can show how a value came about:

```c
ConcordiaData       *data   = concordia_data_compute(&arena, catalog, plan, session);
const NexusJson     *damage = concordia_data_field_get(data, "weapon", "base.iron-sword", "damage");
const ConcordiaStep *steps  = concordia_data_history_get(data, "weapon", "base.iron-sword", "damage", &count);
NexusError          *error  = concordia_patch_append(&patch_file, COP_MULTIPLY, "weapon", "base.iron-sword", "damage", two);
```

The session may be NULL. A patch that does not apply is skipped and listed in
`concordia_data_issues_get`, as is a field that two packages set.
`concordia_patch_append` records a change in a local package, which applies once
the package is reloaded; it refuses a file of a sealed package.

## Dependencies and build

Concordia uses [Nexus](https://github.com/LordMartron94/MergeSource-Nexus)
(files, JSON, hashing, signatures),
[Proteus](https://github.com/LordMartron94/MergeSource-Proteus) (plugins) and
[Ordo](https://github.com/LordMartron94/MergeSource-Ordo) (ordering and
solving). Proteus, `concordia_seal` and the tests use
[Echo](https://github.com/LordMartron94/MergeSource-Echo) (logging). Nexus fetches stb, xxHash, BLAKE3 and Argon2 during configuration, so
the first configure needs network access.

On Debian 12, run `sudo apt install build-essential cmake git libssl-dev`.
Other Linux systems need C and C++ compilers, CMake 3.20+, Git and OpenSSL 3
development files.

Start in a new directory containing this checkout named `concordia`, and clone
the others beside it:

```sh
git clone --branch public https://github.com/LordMartron94/MergeSource-Nexus.git nexus
git clone --branch public https://github.com/LordMartron94/MergeSource-Echo.git echo
git clone --branch public https://github.com/LordMartron94/MergeSource-Proteus.git proteus
git clone --branch public https://github.com/LordMartron94/MergeSource-Ordo.git ordo
```

Save this as `CMakeLists.txt` in the same parent directory:

```cmake
cmake_minimum_required(VERSION 3.20)
project(BuildConcordia LANGUAGES C)
include(CTest)
add_subdirectory(nexus)
add_subdirectory(echo)
add_subdirectory(proteus)
add_subdirectory(ordo)
add_subdirectory(concordia)
```

Build and test from that directory:

```sh
cmake -S . -B build -DCMAKE_BUILD_TYPE=Debug
cmake --build build --parallel 4
ctest --test-dir build -R concordia --output-on-failure
```

CMake consumers link `Concordia::Concordia`. `concordia_seal` is built unless
`CONCORDIA_BUILD_TOOLS` is `OFF`.

## API reference

The [API reference](docs/api/README.md) is generated from the public headers. To read it in a browser, run
this from the Concordia directory and open the address it prints. It needs Python 3.9 or later and no packages.

```sh
python3 docs/api/serve.py
```

## Licence

MIT. See [LICENSE](LICENSE).
