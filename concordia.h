/*
Summary: Concordia manages packages (plugins and content-only mods) on top of
  Proteus: it reads their manifests, plans which load and in what order,
  proposes fixes, starts plugins, and computes patched data with its history.
Description:
  A function returning NexusError* fails only as a whole (an unreadable
  directory, a bad profile, I/O). A problem with one package is never an error:
  it is a ConcordiaIssue. Everything returned lives in the arena given to the
  object's create function, until the caller releases it, and returned pointers
  are read-only. A C array with its count in this file is plain data, which a
  caller indexes, or writes as a literal in a profile or a trust: it is no
  container the caller has to create. Nothing is thread-safe: serialize all use of one catalog and
  what is made from it.
Layer: above Nexus, Proteus and Ordo.
Errors:
  "asserts" in this file means a Nexus precondition: it halts a developer build
  and is compiled out otherwise.
*/
#pragma once

#include <nexus.h>
#include <proteus.h>
#include <proteus_plugin_api.h>

/* ---------------------------------------------------------------------------- */
/* ERRORS                                                                       */
/* ---------------------------------------------------------------------------- */

#define CONCORDIA_ERROR_LIBRARY_IDENTIFIER        NEXUS_PROGRAM_ERROR_LIBRARY_IDENTIFIER_CREATE('C', 'N', 'C', 'D')
#define CONCORDIA_ERROR_LIBRARY_SYSTEM_IDENTIFIER NEXUS_PROGRAM_ERROR_FACILITY_IDENTIFIER_CREATE('L', 'I', 'B', 'R')

/*
Summary: ConcordiaError, what Concordia itself refuses, as
  GLOBAL_CONCORDIA_LIBRARY_*. A failure of a lower layer keeps its own code.
*/
#define CONCORDIA_LIBRARY_ERROR_LIST(X, library, facility)                                                                                           \
  X(CONCORDIA_LIBRARY_REFUSED_MANIFEST, 0U, 1U, library, facility)                                                                                   \
  X(CONCORDIA_LIBRARY_REFUSED_PROFILE, 0U, 2U, library, facility)                                                                                    \
  X(CONCORDIA_LIBRARY_REFUSED_PATCH, 0U, 3U, library, facility)                                                                                      \
  X(CONCORDIA_LIBRARY_UNSEALABLE_FILE, 0U, 4U, library, facility)                                                                                    \
  X(CONCORDIA_LIBRARY_UNKNOWN_PACKAGE, 0U, 5U, library, facility)                                                                                    \
  X(CONCORDIA_LIBRARY_SEALED_PACKAGE, 0U, 6U, library, facility)                                                                                     \
  X(CONCORDIA_LIBRARY_LOADER_TAKEN, 0U, 7U, library, facility)

NEXUS_ERROR_FACILITY_DEFINE(ConcordiaError, CONCORDIA_ERROR_LIBRARY_IDENTIFIER, CONCORDIA_ERROR_LIBRARY_SYSTEM_IDENTIFIER,
                            CONCORDIA_LIBRARY_ERROR_LIST)

/* ---------------------------------------------------------------------------- */
/* PACKAGES                                                                     */
/* ---------------------------------------------------------------------------- */

/*
A package is a directory:
  concordia.json   the manifest
  concordia.sig    the 64-byte Ed25519 signature of concordia.json; absent for
                   an unsigned package
  anything else    a regular file listed with its SHA-256 in the manifest
Manifest:
  {
    "concordia": 1,
    "id": "alice.magic", "name": "Alice's Magic", "version": "1.2.0",
    "binary": "magic.so",
    "requires": [ {"id": "base", "version": ">=1.0.0 <2.0.0"} ],
    "uses":     [ {"id": "bob.ui", "version": "^2.0.0"} ],
    "after": ["carol.tweaks"], "before": [],
    "provides": [ {"name": "inventory-ui", "exclusive": true} ],
    "exclusive": ["minimap-ui"],
    "incompatibilities": [ {"id": "alice.magic.spell-slots", "version": "1.0.0",
        "severity": "breaks",
        "parties": [ {"id": "alice.magic", "version": "*"},
                     {"id": "dan.spells", "version": "^3.0.0"} ],
        "reason": "Both rewrite spell slots."} ],
    "resolves": [ {"id": "eve.other-clash", "version": "^1.0.0"} ],
    "patches": ["patches/spells.json"],
    "declares": ["magic.cast"],
    "hooks": [ {"point": "combat.damage", "replaces": false} ],
    "interfaces": { ... },
    "files": { "patches/spells.json": "<64 hexadecimal characters>" }
  }
"concordia", "id", "name" and "version" are required and every other member is
optional; an unknown member rejects the file. "id" has at most 127 bytes.
"version" is three numbers, each at most 65535. "severity" is "breaks" or
"warns", and an incompatibility needs all five of its members and parties of two
or more different identifiers. "exclusive" names provided names that only one
package may provide, without providing them: any package may carry it, and an
application does so in the manifest of its own package from memory. It holds
while that package is enabled, as a provider's "exclusive" does. "binary" is
absent from a content-only package. "uses" orders a package after another if
it is present. A "version" in "requires", "uses", "resolves" and "parties" is a
version range, and left out it accepts any: "*"; "^x.y.z", at least that version
with the same major; or comparisons =, >, >=, < and <= separated by spaces, all
of which must hold, as in ">=1.0.0 <2.0.0". "declares" lists the hook points a plugin owns.
"interfaces" and "files" are written by concordia_package_seal, never by hand.
"binary" and every entry of "patches" are among "files". A path in "files" uses
"/" and has no empty, "." or ".." part.
Patch file: a JSON array of
  {"op": "add-record"|"remove-record"|"set"|"add"|"multiply"|"remove",
   "type": "weapon", "record": "base.iron-sword", "field": "damage",
   "value": 12}
*/

/*
Summary: ConcordiaSigner is one author's key and what it may sign.
Ownership: identifiers is borrowed for the call that reads the signer.
*/
typedef struct ConcordiaSigner {
  byte        public_key[NEXUS_SIGNATURE_ED25519_PUBLIC_KEY_SIZE];
  const char *identifiers; /* an identifier or namespace, read as Proteus reads a signer's */
} ConcordiaSigner;

/*
Summary: ConcordiaTrust says which packages are accepted. Zeroed, it accepts
  none.
Description:
  A package is signed by a signer when the signature verifies under its key and
  its identifiers cover the package's identifier. A signature that no such
  signer made is refused, also with allow_unsigned, which only accepts a
  package that has no concordia.sig.
Ownership: signers is borrowed for the call that reads the trust.
*/
typedef struct ConcordiaTrust {
  const ConcordiaSigner *signers;
  uint32                 signer_count;
  boolean                allow_unsigned;
} ConcordiaTrust;

/*
Summary: concordia_trust_loader_apply registers the same signers with the loader.
Description:
  A session trusts each verified binary on the loader by its hash itself, so
  unsigned packages need no setting of the loader and allow_unsigned does
  nothing here.
Errors:
  NULL arguments and NULL signers with a signer_count assert, as do a signer's
  identifiers that Proteus refuses. A key of zeros is returned as Proteus's
  INVALID_SIGNER_KEY; the signers before it stay registered.
*/
extern NEXUS_NODISCARD NexusError *concordia_trust_loader_apply(const ConcordiaTrust *trust, PPluginLoader *loader);

/*
Summary: ConcordiaPackage is one verified package in a catalog.
Fields:
  directory  resolved; NULL for a package added from memory
  manifest   dependencies, provides, incompatibilities, hooks, interfaces
*/
typedef struct ConcordiaPackage {
  const char          *identifier;
  const char          *name;
  NexusSemanticVersion version;
  const char          *directory; /* NULL for a package added from memory */
  boolean              has_binary;
  boolean              is_signed;
  const NexusJson     *manifest; /* dependencies, provides, incompatibilities, hooks, interfaces */
} ConcordiaPackage;

/*
Summary: ConcordiaCatalog holds every installed package, possibly several
  versions of one identifier.
*/
typedef struct ConcordiaCatalog ConcordiaCatalog;

/*
Summary: concordia_catalog_create makes an empty catalog.
Returns: the catalog.
Ownership: the catalog and all it holds live in the arena, which is borrowed
  until the caller releases it. There is no destroy.
Errors: a NULL arena asserts.
*/
extern ConcordiaCatalog *concordia_catalog_create(NexusDataArena *arena);
/*
Summary: concordia_catalog_package_add verifies one package directory and adds it.
Description:
  A refused package becomes a catalog issue and the call succeeds. Refused are
  a malformed manifest, a signature no covering signer made, no signature
  without allow_unsigned, a file that differs from its hash, is missing or is
  not listed, a link or a special file in the directory, a path that leaves it,
  and a second copy of an identifier and version (the first added is kept).
  A package whose tree goes deeper than a path can name is refused too.
  What was verified is kept: a later change to the files does not change what
  the catalog holds. A binary is the one file read again, when a session starts
  it, and only as verified: a changed one fails to load until a reload.
Params:
  directory  borrowed; may itself be a link to the package
  trust      borrowed
Errors:
  NULL arguments, NULL signers with a signer_count, and a signer with NULL or
  empty identifiers assert. An unreadable directory or an I/O failure is
  returned, and nothing is added.
*/
extern NEXUS_NODISCARD NexusError *concordia_catalog_package_add(ConcordiaCatalog *catalog, const NexusPath *directory, const ConcordiaTrust *trust);
/*
Summary: concordia_catalog_directory_add adds each subdirectory as a package.
Description:
  In the order of their names' bytes, as concordia_catalog_package_add does.
  A link to a directory is not followed: it is a catalog issue, whose package is
  the link's path. Anything else in the directory is passed over.
Errors:
  As concordia_catalog_package_add. On an error, the packages before the one
  that failed stay added.
*/
extern NEXUS_NODISCARD NexusError *concordia_catalog_directory_add(ConcordiaCatalog *catalog, const NexusPath *directory,
                                                                   const ConcordiaTrust *trust);
/*
Summary: concordia_catalog_memory_add adds a package that the application itself
  supplies, typically its base data. It is trusted.
Description:
  A bad manifest is a catalog issue, whose package is "memory" when the manifest
  gives no identifier; so is a second copy of an identifier and version. The
  package has no files, so a manifest that names a binary, a patch file or
  anything in "files" is refused. patches_json is one patch file and is not
  checked here.
Params:
  manifest_json  copied
  patches_json   may be NULL; copied
Errors: a NULL catalog or manifest_json asserts. Always succeeds otherwise.
*/
extern NEXUS_NODISCARD NexusError *concordia_catalog_memory_add(ConcordiaCatalog *catalog, const char *manifest_json, const char *patches_json);
/*
Summary: concordia_catalog_package_count counts the added packages.
Returns: the count.
Ownership: catalog is borrowed for the call.
Errors: a NULL catalog asserts.
*/
extern uint32 concordia_catalog_package_count(const ConcordiaCatalog *catalog);
/*
Summary: concordia_catalog_package_get gives a package by its place in the order
  of adding.
Returns: the package, at the same address for the arena's life.
Ownership: the catalog's; it lives in the arena.
Errors: a NULL catalog or an index out of range asserts.
*/
extern const ConcordiaPackage *concordia_catalog_package_get(const ConcordiaCatalog *catalog, uint32 index);

/*
Summary: concordia_catalog_package_find finds a package by identifier and
  version.
Returns: the newest installed version when version is NULL, and NULL when there
  is none, also for a version that is not three numbers.
Ownership: the package is the catalog's; the arguments are borrowed for the call.
Errors: a NULL catalog or identifier asserts.
*/
extern const ConcordiaPackage *concordia_catalog_package_find(const ConcordiaCatalog *catalog, const char *identifier, const char *version);
/*
Summary: concordia_catalog_local_add adds the user's own unsealed packages:
  each subdirectory, without a signature or hashes.
Description:
  As concordia_catalog_directory_add, but concordia.sig and "files" are not
  read. A local package is ordered like any other; COK_ORDER_AFTER puts it after
  one it has no tie to. A local package holds data only: one whose manifest names a binary is
  refused, as are a malformed manifest, a missing patch file, a link and a
  special file.
Errors:
  NULL arguments assert. Otherwise as concordia_catalog_directory_add.
*/
extern NEXUS_NODISCARD NexusError *concordia_catalog_local_add(ConcordiaCatalog *catalog, const NexusPath *directory);
/*
Summary: concordia_package_local_create writes a new, empty local package.
Description:
  The directory and its missing ancestors are created. Its manifest names the
  package identifier, at version 1.0.0, and lists one patch file,
  patches/local.json, which holds "[]". A patches/local.json that is there
  already is kept.
Params:
  directory   the package's own directory; borrowed
  identifier  borrowed
Errors:
  NULL arguments assert. Returns CONCORDIA_LIBRARY_REFUSED_MANIFEST, with
  nothing written, for an identifier no manifest may hold and for a directory
  that has a concordia.json, and an OS error for I/O.
See: concordia_patch_append. The manifest requires nothing, so only the bytes
  of the identifier order the package against others it has no tie to;
  COK_ORDER_AFTER says that it patches after one of them.
*/
extern NEXUS_NODISCARD NexusError *concordia_package_local_create(const NexusPath *directory, const char *identifier);
/*
Summary: concordia_catalog_package_reload reads a package's files again after
  they changed.
Description:
  Every added directory of this identifier is verified again, as it was added:
  local, or under a copy of the trust taken then. A directory refused before is
  read again too, and one whose manifest gave no identifier is named by its
  issue's package. A package from memory stays as it is. The packages and issues
  then follow from what was read, as if added in the same order: a refused
  package is gone, which moves the indices after it, so compute plans again.
  Packages and issue lists handed out before stay as they were.
Errors:
  NULL arguments assert. Returns CONCORDIA_LIBRARY_UNKNOWN_PACKAGE for a name
  the catalog never read, and an error for an unreadable directory or an I/O
  failure; the catalog is then unchanged.
*/
extern NEXUS_NODISCARD NexusError *concordia_catalog_package_reload(ConcordiaCatalog *catalog, const char *identifier);

/*
Summary: concordia_package_seal fills in "files" and "interfaces" and signs.
Description:
  It rewrites concordia.json, without the layout the author gave it, and writes
  concordia.sig. A binary is admitted on a loader of its own, which runs none
  of its code, and what it declares becomes "interfaces". It must record the
  package's identifier and version.
Params:
  proteus      may be NULL for a content-only package
  directory    borrowed
  private_key  the signer's 32-byte seed; borrowed
Ownership: everything given is borrowed for the call.
Errors:
  A NULL directory or private_key asserts. Returns
  CONCORDIA_LIBRARY_REFUSED_MANIFEST for a manifest that
  concordia_catalog_package_add would reject, for a binary of another identifier
  or version and for a binary without a proteus,
  CONCORDIA_LIBRARY_UNSEALABLE_FILE for a link or a special file in the
  directory, Proteus's error for a binary it does not
  admit, NEXUS_FILESYSTEM_ERROR_PATH_TOO_LONG for a tree too deep to name, and
  an OS error for I/O. Nothing is written when the package is refused. When the
  signature cannot be written, the manifest that was there is put back; a
  process that dies between the two writes leaves a package that is refused.
*/
extern NEXUS_NODISCARD NexusError *concordia_package_seal(ProteusRuntime *proteus, const NexusPath *directory,
                                                          const byte private_key[NEXUS_SIGNATURE_ED25519_PRIVATE_KEY_SIZE]);

/* ---------------------------------------------------------------------------- */
/* ISSUES                                                                       */
/* ---------------------------------------------------------------------------- */

/*
Summary: ConcordiaIssueKind says what is wrong with a package.
*/
typedef enum ConcordiaIssueKind {
  CIK_REJECTED_MANIFEST,
  CIK_UNTRUSTED,
  CIK_DUPLICATE,
  CIK_MISSING_REQUIREMENT,
  CIK_WRONG_VERSION, /* a warning when it is only used */
  CIK_CYCLE,
  CIK_INCOMPATIBLE,
  CIK_PROVIDER_UNCHOSEN,
  CIK_FIELD_SET_TWICE,
  CIK_INVALID_PATCH,
  CIK_HOOK_REPLACED_TWICE,
  CIK_REQUIREMENT_LEFT_OUT,
  CIK_LOAD_FAILED,
  CIK_HOOK_REFUSED,       /* a warning: the package loaded, without one of its hooks */
  CIK_HOOK_POINT_REFUSED, /* a warning: the package loaded, without one of its hook points */
  CIK_NOT_INSTALLED,      /* the profile enables a package or version that the catalog has not */
  CIK_FORCED_ORDER        /* a warning: a COK_ORDER_AFTER in effect, package after other */
} ConcordiaIssueKind;

/*
Summary: ConcordiaIssue is one problem with one package.
Description:
  package is the package's identifier, or its directory when its manifest gives
  none. other is the second package or the name concerned: the requirement, the
  provided name, or the earlier of two packages that set a field or replace a
  hook point, of which package is the later. A CIK_HOOK_REFUSED and a
  CIK_HOOK_POINT_REFUSED have in other the hook point. A CIK_CYCLE has
  in other what package requires on the cycle, or NULL when forcing an order
  cannot take it out.
  is_overridden says that the profile overrode the problem, so it left nothing
  out; is_warning stays what it is without the override.
*/
typedef struct ConcordiaIssue {
  ConcordiaIssueKind kind;
  boolean            is_warning;    /* FALSE: the package is left out */
  boolean            is_overridden; /* the profile overrode it; it left nothing out */
  const char        *package;
  const char        *other;      /* may be NULL */
  const char *const *candidates; /* CIK_PROVIDER_UNCHOSEN: every provider */
  uint32             candidate_count;
  const char        *incompatibility;         /* may be NULL */
  const char        *incompatibility_version; /* the version of it that holds; NULL for a provided name */
  const char        *resolved_by;             /* the package that resolved it, or NULL */
  const char        *detail;                  /* reason or constraint, human readable */
  const char        *cause;                   /* root package when left out because of another */
} ConcordiaIssue;

/*
Summary: ConcordiaIssues is a list of issues, oldest first.
*/
typedef struct ConcordiaIssues {
  const ConcordiaIssue *items;
  uint32                count;
} ConcordiaIssues;

/*
Summary: concordia_catalog_issues_get gives every package that is refused.
Returns: the issues as they are now; a later add does not change the list.
Ownership: the list is the catalog's; it lives in the arena.
Errors: a NULL catalog asserts.
*/
extern ConcordiaIssues concordia_catalog_issues_get(const ConcordiaCatalog *catalog);
/*
Summary: concordia_issue_format says an issue as one sentence for a person.
Description: an incompatibility that left its package out says so.
Returns: the sentence, in the arena.
Ownership: issue is borrowed for the call.
Errors: a NULL arena, issue or issue->package and an unknown kind assert or panic.
*/
extern const char *concordia_issue_format(NexusDataArena *arena, const ConcordiaIssue *issue);

/* ---------------------------------------------------------------------------- */
/* PROFILE                                                                      */
/* ---------------------------------------------------------------------------- */

/*
The user's choices are plain data: a zeroed profile is valid and empty. There is
no call that forbids an override: an application that forbids one leaves it out
of the profile it passes on.
*/

/*
Summary: ConcordiaReference names one enabled package.
Ownership: the strings are borrowed by whatever reads the reference.
*/
typedef struct ConcordiaReference {
  const char *identifier;
  const char *version; /* NULL: the newest installed */
} ConcordiaReference;

/* Summary: ConcordiaOverrideKind says which rule of a plan an override changes. */
typedef enum ConcordiaOverrideKind {
  COK_IGNORE_INCOMPATIBILITY, /* subject: incompatibility; other: version, range or NULL for all */
  COK_IGNORE_VERSION,         /* subject: a requiring package; other: what its range refuses */
  COK_IGNORE_RESOLVER,        /* subject: package whose "resolves" is switched off */
  COK_CHOOSE_PROVIDER,        /* subject: provided name; other: package */
  COK_ORDER_AFTER             /* subject loads after other */
} ConcordiaOverrideKind;

/*
Summary: ConcordiaOverride is one rule the user changed.
Ownership: the strings are borrowed by whatever reads the override.
*/
typedef struct ConcordiaOverride {
  ConcordiaOverrideKind kind;
  const char           *subject;
  const char           *other;
} ConcordiaOverride;

/*
Summary: ConcordiaProfile is what the user enabled and overrode.
Ownership: the arrays and strings are borrowed by whatever reads the profile.
*/
typedef struct ConcordiaProfile {
  const char               *name;
  const ConcordiaReference *enabled;
  uint32                    enabled_count;
  const ConcordiaOverride  *overrides;
  uint32                    override_count;
} ConcordiaProfile;

/*
A profile file is JSON:
  {
    "concordia": 1,
    "name": "Mine",                                    may be absent
    "enabled": [ {"id": "alice.magic", "version": "1.2.0"} ],   version may be absent
    "overrides": [ {"kind": "order-after", "subject": "a", "other": "b"} ]
  }
The kinds are "ignore-incompatibility", "ignore-version", "ignore-resolver",
"choose-provider" and "order-after". "ignore-version", "choose-provider" and
"order-after" need "other". "enabled" names an identifier once; a file that
names one twice is refused. Of two references to one identifier in a profile
that the application built, the first holds.
*/
/*
Summary: concordia_profile_read reads a profile. A missing file is not an error:
  the profile is empty and *out_found FALSE.
Ownership: everything out_profile points to lives in arena.
Errors: a NULL argument asserts. Returns CONCORDIA_LIBRARY_REFUSED_PROFILE for a file that
  is not JSON, has another format number, a member or kind that is not above,
  lacks one that is needed or enables an identifier twice, and an OS error for I/O. out_profile is then empty
  and *out_found FALSE.
*/
extern NEXUS_NODISCARD NexusError *concordia_profile_read(NexusDataArena *arena, const NexusPath *path, ConcordiaProfile *out_profile,
                                                          boolean *out_found);
/*
Summary: concordia_profile_write writes a profile, replacing the file.
Errors: a NULL argument, a reference without an identifier and an override
  without a subject, or without the "other" its kind needs, assert. Returns
  NEXUS_JSON_ERROR_REFUSED for a text that is not UTF-8 and an OS error for I/O.
*/
extern NEXUS_NODISCARD NexusError *concordia_profile_write(const NexusPath *path, const ConcordiaProfile *profile);

/*
Summary: concordia_profile_enable enables identifier at version, or at the
  newest installed when version is NULL.
Description: enabling an enabled identifier changes its version.
Ownership: what it is given is copied into the arena, and the array the profile
  had is never written into, so a copy of the profile made before stays as it
  was.
Errors: a NULL arena, profile or identifier asserts.
*/
extern void concordia_profile_enable(NexusDataArena *arena, ConcordiaProfile *profile, const char *identifier, const char *version);
/*
Summary: concordia_profile_disable disables identifier; nothing happens when it
  is not enabled.
Ownership: what it is given is copied into the arena, and the array the profile
  had is never written into, so a copy of the profile made before stays as it
  was.
Errors: a NULL arena, profile or identifier asserts.
*/
extern void concordia_profile_disable(NexusDataArena *arena, ConcordiaProfile *profile, const char *identifier);
/*
Summary: concordia_profile_override_add adds an override; one equal in kind,
  subject and other is there once.
Ownership: what it is given is copied into the arena, and the array the profile
  had is never written into, so a copy of the profile made before stays as it
  was.
Errors: a NULL arena, profile, override or override->subject asserts.
*/
extern void concordia_profile_override_add(NexusDataArena *arena, ConcordiaProfile *profile, const ConcordiaOverride *override);
/*
Summary: concordia_profile_override_remove removes the override equal in kind,
  subject and other, if there is one.
Ownership: what it is given is copied into the arena, and the array the profile
  had is never written into, so a copy of the profile made before stays as it
  was.
Errors: a NULL arena, profile, override or override->subject asserts.
*/
extern void concordia_profile_override_remove(NexusDataArena *arena, ConcordiaProfile *profile, const ConcordiaOverride *override);
/*
Summary: concordia_issue_override_get gives the override that would silence this
  issue.
Returns: FALSE when none can: no override silences a problem of trust, of a
  manifest, of loading or of an interface. TRUE for a wrong version, an
  incompatibility (at its incompatibility_version), an unchosen provider (the first candidate, which can load
  where one can) and a cycle whose "other" is set.
Ownership: the strings in out_override are the issue's.
Errors: a NULL argument and an unknown kind assert or panic.
*/
extern boolean concordia_issue_override_get(const ConcordiaIssue *issue, ConcordiaOverride *out_override);

/* ---------------------------------------------------------------------------- */
/* PLAN                                                                         */
/* ---------------------------------------------------------------------------- */

/* What loads and in which order. Planning reads nothing further and runs no plugin code. */

/*
Summary: ConcordiaPlan is what loads, in which order, and why the rest does not.
Ownership: from concordia_plan_compute; it lives in the arena given there.
*/
typedef struct ConcordiaPlan {
  const uint32   *order; /* catalog indices, first to load first */
  uint32          count;
  ConcordiaIssues issues; /* the catalog's issues included */
} ConcordiaPlan;

/*
Summary: concordia_plan_compute orders the enabled packages that can load and
  says why each other one cannot.
Description:
  Each package comes after what it "requires". "uses", "after" and "before" are
  honoured unless that closes a cycle, "uses" first; a preference that is
  dropped is no issue. Of packages that could load next, the one first by the
  bytes of its identifier does, so the same catalog contents and profile give
  the same plan in any order of adding. Only enabled packages load: a
  requirement that is installed but not enabled is missing. Of two references to
  one identifier in the profile the first holds.
  A requirement or use that names no enabled package is met by the enabled
  packages that "provide" the name; with a version range it is at a wrong version.
  An incompatibility, at the newest version an enabled package declares, holds
  when every party would load at a version it names.
  A "breaks" one then leaves out the party enabled last, unless a package that
  loads "resolves" it and COK_IGNORE_RESOLVER does not switch that off. A name
  that an enabled package calls "exclusive", as its provider or by the
  manifest's own member, is such an incompatibility among its providers, with
  the name as its identifier and any range resolving it: the one chosen with
  COK_CHOOSE_PROVIDER is kept, else the one enabled first. Without that choice,
  what requires the name is left out too. An enabled provider that was chosen
  and cannot load is not replaced: the other providers are still left out, the
  name stays unprovided, and what requires it names the chosen one as its cause.
  A choice that names no enabled provider is no choice.
  Clashes are settled from the one whose loser was enabled first. A package that
  lost one is taken back, once, when a package it lost to is then left out; what
  a resolver that comes back this way would resolve stays left out.
  No provided name may be the identifier of an installed package: its provider
  is left out, CIK_INCOMPATIBLE with the name in other, also when that package
  is not enabled. When it is enabled after the provider, it is the later of the
  two and is the one left out.
  A package that provides a name it requires itself meets that requirement.
  COK_IGNORE_VERSION accepts the version there is for one requirement or use.
  COK_IGNORE_INCOMPATIBILITY lets every party of an incompatibility, or of an
  exclusive name, load. Each is reported with is_overridden. So is every
  COK_ORDER_AFTER between two packages that load, as a CIK_FORCED_ORDER.
  COK_ORDER_AFTER orders one enabled package after another, before any "uses",
  "after" or "before". Where the other requires it, the requirement must still
  be met and no longer orders the two, which is a CIK_CYCLE with is_overridden.
  A forced order that runs against a longer chain of requirements, or against
  another forced order, is a cycle.
Returns: the plan. Its issues are the catalog's, then what is missing, not
  installed or at a wrong version, then clashes and unchosen providers as they
  are settled, then cycles and what was left out because of another, which give
  the package whose own problem is the root in cause, then overridden cycles,
  forced orders, and incompatibilities that left nothing out: warnings, resolved
  and ignored ones.
Ownership: the plan lives in arena; strings in it are also the catalog's, which
  must outlive it.
Errors: a NULL argument asserts.
*/
extern const ConcordiaPlan *concordia_plan_compute(NexusDataArena *arena, const ConcordiaCatalog *catalog, const ConcordiaProfile *profile);

/* ---------------------------------------------------------------------------- */
/* PROPOSAL                                                                     */
/* ---------------------------------------------------------------------------- */

/* A changed profile under which everything holds, chosen by Ordo's solver. It is never applied. */

/* Summary: ConcordiaProposalStatus says whether there is a profile that holds. */
typedef enum ConcordiaProposalStatus {
  CPS_UNCHANGED, /* the profile already holds */
  CPS_PROPOSED,
  CPS_IMPOSSIBLE, /* issues say why */
  CPS_GAVE_UP     /* the step limit was reached */
} ConcordiaProposalStatus;

/* Summary: ConcordiaChangeKind says what one change of a proposal does. */
typedef enum ConcordiaChangeKind {
  CCK_ENABLE,
  CCK_DISABLE,
  CCK_VERSION,
  CCK_PROVIDER,
  CCK_OVERRIDE
} ConcordiaChangeKind;

/*
Summary: ConcordiaChange is one difference between a proposed profile and the
  given one.
Ownership: the strings are the proposal's.
*/
typedef struct ConcordiaChange {
  ConcordiaChangeKind   kind;
  ConcordiaOverrideKind override_kind; /* of a CCK_OVERRIDE, which it says; else to be ignored */
  const char           *subject;
  const char           *from; /* may be NULL */
  const char           *to;   /* may be NULL; of a CCK_OVERRIDE, the override's "other" */
} ConcordiaChange;

/*
Summary: concordia_change_format says a change as one sentence for a person, as
  what to do: nothing has been applied.
Returns: the sentence, in the arena.
Ownership: change is borrowed for the call.
Errors: a NULL arena, change or change->subject and an unknown kind or
  override_kind assert or panic, as does a NULL "from" or "to" where the kind
  needs it: a CCK_VERSION both, a CCK_PROVIDER and the overrides that take an
  "other" their "to".
*/
extern const char *concordia_change_format(NexusDataArena *arena, const ConcordiaChange *change);

/* What a proposal may do besides enabling packages, choosing versions and providers. */
#define CONCORDIA_PROPOSE_DISABLE 0x1U
#define CONCORDIA_PROPOSE_IGNORE  0x2U

/* Summary: ConcordiaProposalOptions bounds a proposal and says what it may do. */
typedef struct ConcordiaProposalOptions {
  uint64 step_limit; /* 0: a default */
  uint32 allowed;    /* CONCORDIA_PROPOSE_* */
} ConcordiaProposalOptions;

/*
Summary: ConcordiaProposal is the answer of concordia_proposal_compute.
Ownership: it lives in the arena given there.
*/
typedef struct ConcordiaProposal {
  ConcordiaProposalStatus status;
  ConcordiaProfile        profile; /* CPS_PROPOSED only */
  const ConcordiaChange  *changes; /* how it differs from the given profile */
  uint32                  change_count;
  ConcordiaIssues         issues;
} ConcordiaProposal;

/*
Summary: concordia_proposal_compute gives a changed profile under which every
  enabled package loads, and applies nothing.
Description:
  It enables packages and chooses versions, providers and resolvers. It disables
  a package or adds an override only when options allow it. It keeps what is
  enabled before it ignores nothing, then keeps a chosen version, then enables
  no provider but the chosen one, then prefers the newest version.
Params: options  may be NULL: the default step limit, nothing more allowed
Returns: the proposal. Its issues are those of the given profile's plan when
  nothing changes or the search gave up, those of the proposed profile's plan
  when there is one, and why nothing holds when it is impossible.
Ownership: the proposal lives in arena; strings in it are also the catalog's and
  the profile's, which must outlive it.
Errors: a NULL arena, catalog or profile asserts.
*/
extern const ConcordiaProposal *concordia_proposal_compute(NexusDataArena *arena, const ConcordiaCatalog *catalog, const ConcordiaProfile *profile,
                                                           const ConcordiaProposalOptions *options);

/* ---------------------------------------------------------------------------- */
/* SESSION                                                                      */
/* ---------------------------------------------------------------------------- */

/* The planned packages, started. */

/*
Summary: ConcordiaSession is what one start of a plan loaded.
Ownership: from concordia_session_start; release with concordia_session_stop.
  It borrows the loader and the catalog, which must outlive it, and whose arena
  must also outlive every plugin that holds a table the session offered.
*/
typedef struct ConcordiaSession ConcordiaSession;

/*
Summary: concordia_session_start loads the planned plugins, in plan order.
Description:
  The application has created loader, set its trust rules and offered its
  interfaces. Each plugin's binary is trusted on the loader by the manifest's
  hash for its own admission alone and admitted only if the image the loader
  reads has that hash, also on a loader that admits without authentication. It
  is checked against the manifest (identifier, version and interfaces) before
  any of its code runs, connected and started. It is connected, for each interface it requires and
  the host does not offer, to a package it requires or uses that exports it;
  with several, the last in load order. A package that fails becomes a session
  issue, CIK_LOAD_FAILED, and each one that requires it
  CIK_REQUIREMENT_LEFT_OUT; the rest load. A package without a binary has
  nothing to start.
  The session offers concordia.values and concordia.hooks on the loader. Once
  every plugin has started it links the hook chains and computes the patched
  data, which plugins use from then on; field_get and point_get give NULL
  before that. What field_get gives is valid until the session is stopped.
  Stopping, and a start that returns no session, withdraw both offers from the
  loader: a plugin that requires either is then refused. A plugin that the
  application itself loaded while they were offered keeps its tables, which stay
  safe while the catalog's arena lives: field_get and point_get give NULL,
  hook_add FALSE and point_declare does nothing. For that each start takes a
  little of that arena that stays taken. A loader runs one session at a time,
  since the two offers are by name: one that already offers concordia.values
  or concordia.hooks takes no other session.
  Two packages that replace one hook point are a session issue,
  CIK_HOOK_REPLACED_TWICE, a warning.
  A requirement that a forced order runs against starts later than what requires
  it: that one is started anyway, not connected to it, and stays started when the
  later one fails.
Params:
  catalog      borrowed; the one the plan was computed from
  plan         read during the call
  loader       borrowed until the session is stopped
  journal      may be NULL; names the package while it starts, and is empty
    once the start has returned. See concordia_journal_read.
  out_session  out
Errors:
  A NULL catalog, plan, loader or out_session asserts. Returns
  CONCORDIA_LIBRARY_LOADER_TAKEN for a loader that already offers
  concordia.values or concordia.hooks, a session's or the application's own,
  having done nothing but set *out_session to NULL; and an error when
  the journal cannot be written or a failed plugin cannot be released; the
  plugins started are then stopped and *out_session is NULL. When one of them
  does not unload, the error has that code, holds the first one as its
  contained_error, and *out_session is the session, to be stopped again.
*/
extern NEXUS_NODISCARD NexusError *concordia_session_start(const ConcordiaCatalog *catalog, const ConcordiaPlan *plan, PPluginLoader *loader,
                                                           const NexusPath *journal, ConcordiaSession **out_session);
/*
Summary: concordia_session_issues_get gives what failed to load.
Returns: the issues, valid until the session is stopped.
Ownership: the session's.
Errors: a NULL session asserts.
*/
extern ConcordiaIssues concordia_session_issues_get(const ConcordiaSession *session);
/*
Summary: concordia_session_plugin_get gives a started plugin, for binding its
  exports to the host.
Returns: the plugin, or NULL when that package did not start or has no binary.
Ownership: the session's; do not unload or destroy it.
See: to bind an interface the plugin exports, require it on the loader before
  concordia_session_start (PROTEUS_REQUIRE, optional) and bind it afterwards
  (PROTEUS_BIND), which asserts for an interface that was never required.
Errors: a NULL session or identifier asserts.
*/
extern PPlugin *concordia_session_plugin_get(const ConcordiaSession *session, const char *identifier);
/*
Summary: concordia_session_stop unloads the plugins in reverse load order,
  withdraws concordia.values and concordia.hooks and releases the session.
Errors:
  A NULL session asserts. Returns Proteus's error for a plugin that does not
  unload; the session then keeps it, those before it and the offers, to be
  stopped again.
*/
extern NEXUS_NODISCARD NexusError *concordia_session_stop(ConcordiaSession *session);
/*
Summary: concordia_journal_read gives the package that was starting when the
  last run died.
Params: out_identifier  out; in the arena, or NULL when no start was cut short
  and when there is no journal file
Errors:
  NULL arguments assert. Returns an error for a journal that cannot be read or
  is longer than a plugin identifier.
*/
extern NEXUS_NODISCARD NexusError *concordia_journal_read(NexusDataArena *arena, const NexusPath *journal, const char **out_identifier);

/* ---------------------------------------------------------------------------- */
/* DATA                                                                         */
/* ---------------------------------------------------------------------------- */

/* The patches of the planned packages, applied in order, with history. Needs no session. */

/*
Summary: ConcordiaData is the records that the planned packages' patches leave,
  by type and name, with the history of every field.
Ownership: from concordia_data_compute; it lives in the arena given there.
  It borrows the catalog, which must outlive it.
*/
typedef struct ConcordiaData ConcordiaData;

/* Summary: ConcordiaOperation is what one entry of a patch file does. */
typedef enum ConcordiaOperation {
  COP_ADD_RECORD,
  COP_REMOVE_RECORD,
  COP_SET,
  COP_ADD,
  COP_MULTIPLY,
  COP_REMOVE
} ConcordiaOperation;

/*
Summary: concordia_data_compute applies the patches of the planned packages.
Description:
  Packages patch in plan order, each its patch files in the order its manifest
  lists them. An operation is an object with "op", "type", "record" and, as
  listed here, "field" and "value"; the names are strings that are not empty:
    add-record     value, an object of the record's fields; there must be no
                   such record
    remove-record  neither
    set            field and value; the field need not be there yet
    add, multiply  field and value, both numbers
    remove         field
  Two numbers written without fraction or exponent add and multiply exactly,
  within int64; otherwise the result is a double and is written as one.
  An operation of another form, one on a record or field that does not fit it
  and one whose result does not fit a number is skipped as a CIK_INVALID_PATCH
  warning, and the rest apply; so is a patch file that is not a JSON array. A
  "set" of a field that another package's "set" still holds is applied with a
  CIK_FIELD_SET_TWICE warning.
Params:
  plan     read during the call; computed from this catalog
  session  may be NULL (tools). With one, the packages it did not load, after a
    failure of their own or of a requirement, do not patch
Returns: the data.
Errors: a NULL arena, catalog or plan asserts.
*/
extern ConcordiaData *concordia_data_compute(NexusDataArena *arena, const ConcordiaCatalog *catalog, const ConcordiaPlan *plan,
                                             const ConcordiaSession *session);
/*
Summary: concordia_data_issues_get gives what was skipped and what was set
  twice, in the order of the operations.
Description:
  Each issue is a warning. detail names the patch file, when it has a path, and
  the operation's index in it, or the type, record and field set twice.
Ownership: the list is the data's; it lives in its arena.
Errors: a NULL data asserts.
*/
extern ConcordiaIssues concordia_data_issues_get(const ConcordiaData *data);
/*
Summary: concordia_data_type_count counts the types that have a record.
Ownership: data is borrowed for the call.
Errors: a NULL data asserts.
*/
extern uint32 concordia_data_type_count(const ConcordiaData *data);
/*
Summary: concordia_data_type_get gives a type by its place in the order of the
  names' bytes.
Ownership: the name is the data's.
Errors: a NULL data or an index out of range asserts.
*/
extern const char *concordia_data_type_get(const ConcordiaData *data, uint32 index);
/*
Summary: concordia_data_record_count counts a type's records; 0 for an unknown
  type.
Ownership: data and type are borrowed for the call.
Errors: a NULL argument asserts.
*/
extern uint32 concordia_data_record_count(const ConcordiaData *data, const char *type);
/*
Summary: concordia_data_record_name_get gives a record's name by its place in
  the order of the names' bytes.
Ownership: the name is the data's.
Errors: a NULL argument, an unknown type or an index out of range asserts.
*/
extern const char *concordia_data_record_name_get(const ConcordiaData *data, const char *type, uint32 index);
/*
Summary: concordia_data_record_get gives a record after all patches, as an
  object of its fields; NULL when there is none.
Ownership: the value is the data's.
Errors: a NULL argument asserts.
*/
extern const NexusJson *concordia_data_record_get(const ConcordiaData *data, const char *type, const char *record);
/*
Summary: concordia_data_field_get gives one field after all patches; NULL when
  there is none.
Description:
  Of a number, "real" is the nearest double; "integer" holds it only when it is
  written without fraction or exponent, and is 0 otherwise.
Ownership: the value is the data's.
Errors: a NULL argument asserts.
*/
extern const NexusJson *concordia_data_field_get(const ConcordiaData *data, const char *type, const char *record, const char *field);

/*
Summary: ConcordiaStep is one operation that touched a field.
Description:
  "add-record" is a step on each field it gives, and "remove-record" on each
  field the record then had; a skipped operation is no step. Every operation but
  "add" and "multiply" discards the steps before it.
*/
typedef struct ConcordiaStep {
  const char        *package;
  const char        *patch_file; /* relative to the package; NULL for a memory package */
  uint32             index;      /* of the operation in that file */
  ConcordiaOperation operation;
  const NexusJson   *operand;       /* NULL for a removal; the field's value for "add-record" */
  const NexusJson   *result;        /* the field after this step; NULL when removed */
  boolean            is_superseded; /* a later step discards it */
} ConcordiaStep;

/*
Summary: concordia_data_history_get gives every step that touched one field,
  oldest first. A removed field and record keep theirs.
Params: out_count  out
Returns: the steps, or NULL with a count of 0 when nothing touched the field.
Ownership: the steps are the data's.
Errors: a NULL argument asserts.
*/
extern const ConcordiaStep *concordia_data_history_get(const ConcordiaData *data, const char *type, const char *record, const char *field,
                                                       uint32 *out_count);

/*
Summary: concordia_patch_append appends one operation to a patch file of a local
  package.
Description:
  Only a local package is appended to: a file below a sealed package, one with a
  concordia.sig or "files", is refused.
  The file is rewritten, without the layout it had: first beside itself, under
  its name with ".tmp", which then takes its place. It takes effect once the
  package is reloaded.
Params:
  patch_file  an existing patch file; borrowed
  field       NULL for "add-record" and "remove-record"
  value       NULL for "remove-record" and "remove"
Errors:
  A NULL patch_file, type or record, an unknown operation and a field or value
  that the operation does not take, or lacks, assert. Returns
  CONCORDIA_LIBRARY_REFUSED_PATCH for a file that is a JSON value but no array
  and for an empty name or a value the operation cannot have, Nexus's error for
  a file that is not JSON, CONCORDIA_LIBRARY_SEALED_PACKAGE for a sealed one, and an OS error for I/O. The file
  is then as it was.
*/
extern NEXUS_NODISCARD NexusError *concordia_patch_append(const NexusPath *patch_file, ConcordiaOperation operation, const char *type,
                                                          const char *record, const char *field, const NexusJson *value);

/* ---------------------------------------------------------------------------- */
/* PLUGIN SIDE                                                                  */
/* ---------------------------------------------------------------------------- */

/*
Concordia offers these to plugins; the context arrives in the table, as with any
Proteus interface. A hook point is listed in its owner's manifest ("declares")
and declared in code before the owner's load returns. A hook is listed in its
plugin's "hooks"; the point's owner is required or used, so it starts first.
Chains follow load order.
  A plugin calls point_declare and hook_add from its load. What arrives through
a plugin's table is that plugin's, so a call made through it while another
plugin starts is refused. A declaration that is refused - not listed, of a name
already declared, or outside the plugin's own load - is a CIK_HOOK_POINT_REFUSED
session issue, and the refused plugin's point_get gives NULL for a point that
another declared. hook_add returns FALSE, with a CIK_HOOK_REFUSED session issue,
for a hook the manifest does not list, a point that is not declared, a plugin
that neither requires nor uses the point's owner, and a call outside the
plugin's own load. After the start both do nothing and report nothing.
  out_next is written when every plugin has started, so it must stay where it is
while the plugin is loaded. A hook replaces when its manifest entry says so; that
is what the warning about two replacements goes by.
  The points and hooks of a plugin that fails to start or unloads leave their
chains with it, so an earlier plugin that calls its point while it unloads
reaches no unloaded code. A NULL argument asserts.
*/

/* Summary: ConcordiaFunction is a function of any type on a hook chain; cast it to the point's. */
typedef void ConcordiaFunction(void);

#define CONCORDIA_HOOKS_IDENTIFIER  "concordia.hooks"
#define CONCORDIA_VALUES_IDENTIFIER "concordia.values"

/*
Summary: the functions of concordia.hooks. point_declare: the owner of a hook
  point declares it with its own function. hook_add: out_next receives the next
  link once every plugin has started; the hook calls it, or not if it replaces.
  point_get: the head of the chain, which the owner calls, cast to its own type;
  valid once every plugin has started.
*/
#define CONCORDIA_HOOKS_FUNCTIONS(F, I)                                                                                                              \
  F(I, void, point_declare, const char *, point, ConcordiaFunction *, original)                                                                      \
  F(I, boolean, hook_add, const char *, point, ConcordiaFunction *, hook, ConcordiaFunction **, out_next)                                            \
  F(I, ConcordiaFunction *, point_get, const char *, point)

#define CONCORDIA_HOOKS_TYPES(STRUCT, OPAQUE) OPAQUE(ConcordiaFunction)

PROTEUS_INTERFACE_DEFINE(ConcordiaHooks, CONCORDIA_HOOKS_IDENTIFIER, 1, 0, CONCORDIA_HOOKS_FUNCTIONS, CONCORDIA_HOOKS_TYPES)

/* Read access to the patched data, for plugins. */
#define CONCORDIA_VALUES_FUNCTIONS(F, I) F(I, const NexusJson *, field_get, const char *, type, const char *, record, const char *, field)

/* A plugin reads the fields of a value itself, so its layout is compared. */
#define CONCORDIA_JSON_FIELDS(M)                                                                                                                     \
  M(NexusJson, NexusJsonKind, kind)                                                                                                                  \
  M(NexusJson, boolean, boolean_value)                                                                                                               \
  M(NexusJson, int64, integer)                                                                                                                       \
  M(NexusJson, real64, real)                                                                                                                         \
  M(NexusJson, const char *, text)                                                                                                                   \
  M(NexusJson, NexusJson *const *, items)                                                                                                            \
  M(NexusJson, const char *const *, keys)                                                                                                            \
  M(NexusJson, uint32, count)

#define CONCORDIA_VALUES_TYPES(STRUCT, OPAQUE) STRUCT(NexusJson, CONCORDIA_JSON_FIELDS) OPAQUE(NexusJsonKind)

PROTEUS_INTERFACE_DEFINE(ConcordiaValues, CONCORDIA_VALUES_IDENTIFIER, 1, 0, CONCORDIA_VALUES_FUNCTIONS, CONCORDIA_VALUES_TYPES)
