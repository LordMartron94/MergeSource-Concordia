# Concordia

Concordia manages the packages an application loads.

## Language

**Package**:
A directory with a manifest that names every other file by its hash: what is installed, signed and loaded.
_Avoid_: Mod (which is one use of a package), bundle

**Local package**:
One of the user's own packages, loaded without a signature or hashes. It holds data only.

**Plugin**:
The binary of a package that has one.

**Session**:
One start of a plan: the plugins it loaded and what failed.

**Hook point**:
A function of one plugin, under a name, that other plugins may hook.

**Hook**:
A plugin's function in the chain of a hook point, called before the links of plugins earlier in load order. One that replaces does not call them.
_Avoid_: Patch (which changes data), detour

**Journal**:
A file that names the plugin that is starting, so that a run that dies says which.

**Manifest**:
The package's `concordia.json`.

**Sealing**:
Writing each file's hash into the manifest and signing it.

**Signer**:
A key that an application trusts for one identifier or a namespace.

**Catalog**:
Every package an application has added and Concordia has verified.
_Avoid_: Registry, repository

**Profile**:
The user's choices: which packages are enabled, at which version, and the overrides.

**Override**:
A choice in a profile against what the packages declare, such as an ignored version range or a forced order. Each one in effect is reported. No override silences a trust or interface check.
_Avoid_: Exception, suppression

**Plan**:
The enabled packages that load, in order, with an issue for each problem.

**Proposal**:
A changed profile under which every enabled package loads, with the list of what it changes. Nothing is applied until the application takes its profile.
_Avoid_: Fix, solution

**Provided name**:
A name that packages offer, which another may require in place of one of them. An exclusive name takes one provider; a provider or any other package may call it exclusive. No provided name is a package's identifier.
_Avoid_: Virtual package, capability

**Incompatibility**:
A record, with an identifier and a version, that says which packages do not work together and whether that breaks or only warns.
_Avoid_: Conflict

**Resolver**:
A package that makes the parties of an incompatibility work together, so that both load.

**Patch**:
One operation on the data: adding or removing a record, or setting, adding to, multiplying or removing a field.

**Record**:
Fields under a type and a name, made and changed by patches.

**Step**:
One patch that touched a field. A later step may supersede it.

**Issue**:
One problem with one package, with a reason. A problem that stops a whole call is an error instead.
