#pragma once

#include <nexus.h>

#include "../concordia.h"

#define C_MANIFEST_FILE  "concordia.json"
#define C_SIGNATURE_FILE "concordia.sig"

/* Manifest members that more than one file names. */
#define C_MEMBER_FORMAT            "concordia"
#define C_MEMBER_ID                "id"
#define C_MEMBER_NAME              "name"
#define C_MEMBER_VERSION           "version"
#define C_MEMBER_BINARY            "binary"
#define C_MEMBER_PATCHES           "patches"
#define C_MEMBER_INTERFACES        "interfaces"
#define C_MEMBER_FILES             "files"
#define C_MEMBER_REQUIRES          "requires"
#define C_MEMBER_USES              "uses"
#define C_MEMBER_AFTER             "after"
#define C_MEMBER_BEFORE            "before"
#define C_MEMBER_RESOLVES          "resolves"
#define C_MEMBER_REASON            "reason"
#define C_MEMBER_PARTIES           "parties"
#define C_MEMBER_SEVERITY          "severity"
#define C_MEMBER_INCOMPATIBILITIES "incompatibilities"
#define C_MEMBER_EXCLUSIVE         "exclusive"
#define C_MEMBER_PROVIDES          "provides"
#define C_MEMBER_DECLARES          "declares"
#define C_MEMBER_HOOKS             "hooks"
#define C_MEMBER_POINT             "point"
#define C_MEMBER_REPLACES          "replaces"

#define C_QUOTE   "\""       /* around a name in a fault */
#define C_REFUSAL "'%s': %s" /* a file or directory, and why it is refused */

#define C_FAULT_DIFFERS "\"%s\" differs from its hash" /* a file of a package */

#define C_FAULT_NOT_INSTALLED "it is not installed" /* what a profile enables and no catalog has */

/* Why packages cannot load together, as a plan and a proposal both say it. */
#define C_FAULT_EXCLUSIVE    "only one package may provide %s"
#define C_FAULT_NAME_TAKEN   "%s is both a package and a provided name"
#define C_FAULT_NAME_VERSION "a provided name takes no version range"

#define C_FORMAT_NUMBER 1 /* of a manifest and of a profile */

#define C_SEVERITY_BREAKS "breaks" /* an incompatibility that leaves a party out */

/* What sealing refuses and a session reports about a binary of another package. */
#define C_FAULT_IDENTITY "the binary records another identifier or version than the manifest"

/* A patch file as it was verified, so that the bytes used are those. */
typedef struct CPatch {
  const char *path;
  const char *text; /* a 0 follows its last byte */
  uint_large  size;
} CPatch;

/* A verified package. The public part comes first. */
typedef struct CPackage {
  ConcordiaPackage package;

  CPatch *patches; /* in manifest order */
  uint32  patch_count;
} CPackage;

/* What verifying one directory found: a package, or why there is none. */
typedef struct CVerification {
  CPackage          *package; /* NULL when the package is refused */
  ConcordiaIssueKind kind;
  const char        *identifier; /* NULL when the manifest gives none */
  const char        *detail;
} CVerification;

/* ---------------------------------------------------------------------------- */
/* VERSION                                                                       */
/* ---------------------------------------------------------------------------- */

/* Summary: reads "major.minor.patch", each at most 65535 and without a leading zero. */
extern boolean c_version_parse(const char *text, NexusSemanticVersion *out_version);

/*
Summary: reads a version range: "*", "^x.y.z" (at least that version, same
  major), or comparisons =, >, >=, < and <= separated by spaces, all of which
  must hold. FALSE when text is none of these; else out_holds says whether
  version is in the range.
*/
extern boolean c_version_range_parse(const char *text, NexusSemanticVersion version, boolean *out_holds);

/* Summary: a version of a verified manifest, which parses; panics else. */
extern NexusSemanticVersion c_version_verified_parse(const char *text);

/* Summary: TRUE when version is in a range of a verified manifest; NULL takes every version. */
extern boolean c_version_range_holds(const char *range, NexusSemanticVersion version);

/* ---------------------------------------------------------------------------- */
/* ISSUE                                                                         */
/* ---------------------------------------------------------------------------- */

/* Summary: an issue of one package that leaves it out; other and detail may be NULL. */
extern ConcordiaIssue c_issue_create(ConcordiaIssueKind kind, const char *package, const char *other, const char *detail);

/* ---------------------------------------------------------------------------- */
/* CATALOG                                                                       */
/* ---------------------------------------------------------------------------- */

/* Summary: the arena the catalog lives in, for what must last as long. */
extern NexusDataArena *c_catalog_arena_get(const ConcordiaCatalog *catalog);

/* ---------------------------------------------------------------------------- */
/* MANIFEST                                                                      */
/* ---------------------------------------------------------------------------- */

typedef enum CMemberKind {
  CMK_FORMAT,     /* the format number */
  CMK_TEXT,       /* any string */
  CMK_STRING,     /* not empty */
  CMK_IDENTIFIER, /* a string no longer than a plugin identifier */
  CMK_VERSION,
  CMK_RANGE, /* a version range */
  CMK_BOOLEAN,
  CMK_SEVERITY,
  CMK_STRINGS, /* an array of strings */
  CMK_OBJECTS, /* an array of objects of the listed members */
  CMK_TABLE,   /* any object */
  CMK_ANY,     /* any value */
  CMK_HASHES   /* an object of paths and SHA-256 digests */
} CMemberKind;

typedef struct CMember CMember;

struct CMember {
  const char    *name;
  CMemberKind    kind;
  boolean        is_required;
  const CMember *members; /* CMK_OBJECTS, ended by a NULL name */
};

/*
Summary: what is wrong with a JSON object that must have the listed members and
  no other, or NULL. A profile's form is checked with it too.
*/
extern const char *c_manifest_form_check(NexusDataArena *arena, const NexusJson *object, const CMember *members);

/* Summary: what is wrong with the form of a parsed manifest, or NULL. */
extern const char *c_manifest_check(NexusDataArena *arena, const NexusJson *manifest);

/* Summary: NULL when the binary and every patch file the manifest names are among files, else what is wrong. */
extern const char *c_manifest_references_check(NexusDataArena *arena, const NexusJson *manifest, const char *const *files, uint32 file_count);

/* Summary: the entry of a package's "provides" for name, or NULL. */
extern const NexusJson *c_manifest_provision_find(const ConcordiaPackage *package, const char *name);

/* Summary: TRUE when the package's own "exclusive" lists name, which it need not provide. */
extern boolean c_manifest_exclusive_check(const ConcordiaPackage *package, const char *name);

/* Summary: TRUE when an entry of "provides" calls its name exclusive. */
static NEXUS_MAYBE_UNUSED boolean c_manifest_provision_is_exclusive(const NexusJson *provision) {
  return nexus_json_member_boolean_get(provision, C_MEMBER_EXCLUSIVE, FALSE);
}

/* ---------------------------------------------------------------------------- */
/* INTERFACES                                                                    */
/* ---------------------------------------------------------------------------- */

/*
Summary: writes what an admitted plugin declares, as a manifest's "interfaces"
  records it: "requires" and "provides", each in the image's order.
*/
extern void c_interfaces_write(NexusJsonWriter *writer, PPluginLoader *loader, PPlugin *plugin);

/* Summary: NULL when the admitted plugin records this identifier and version, else C_FAULT_IDENTITY. */
extern const char *c_interfaces_identity_check(PPluginLoader *loader, PPlugin *plugin, const char *identifier, NexusSemanticVersion version);

/* ---------------------------------------------------------------------------- */
/* PATCH                                                                         */
/* ---------------------------------------------------------------------------- */

/* One operation of a patch file. field and value are NULL where the operation takes none. */
typedef struct CPatchOperation {
  ConcordiaOperation operation;
  const char        *type;
  const char        *record;
  const char        *field;
  const NexusJson   *value;
} CPatchOperation;

/* Summary: reads one entry of a patch file. NULL, or what is wrong with its form. */
extern const char *c_patch_operation_read(NexusDataArena *arena, const NexusJson *entry, CPatchOperation *out_operation);

/* ---------------------------------------------------------------------------- */
/* HOOKS: the points and hooks of one session, in the order they arrived         */
/* ---------------------------------------------------------------------------- */

/* A declared hook point. */
typedef struct CHookPoint {
  const char        *name;
  ConcordiaFunction *original;
  uint32             entry; /* of the plan, whose plugin declared it */
} CHookPoint;

/* A hook on a declared point. */
typedef struct CHook {
  const char         *point; /* the name of its point */
  ConcordiaFunction  *hook;
  ConcordiaFunction **out_next; /* the plugin's, which receives the next link */

  uint32  entry;          /* of the plan, whose plugin added it */
  boolean is_replacement; /* what the manifest says of it */
} CHook;

/* A zeroed one is empty. */
typedef struct CHooks {
  CHookPoint *points;
  uint32      point_count;
  uint32      point_capacity;

  CHook *items;
  uint32 count;
  uint32 capacity;
} CHooks;

/* Summary: the point of that name, or NULL. */
extern const CHookPoint *c_hooks_point_find(const CHooks *hooks, const char *name);

/* Summary: appends a copy of point, whose name outlives hooks. */
extern void c_hooks_point_add(NexusDataArena *arena, CHooks *hooks, const CHookPoint *point);

/* Summary: appends a copy of hook, whose point is declared. */
extern void c_hooks_add(NexusDataArena *arena, CHooks *hooks, const CHook *hook);

/* Summary: gives each hook its next link: the hook added before it on its point, or the original. */
extern void c_hooks_link(const CHooks *hooks);

/* Summary: the head of a point's chain, the last hook added or else the original; NULL for an undeclared point. */
extern ConcordiaFunction *c_hooks_head_get(const CHooks *hooks, const char *name);

/*
Summary: drops what entry number and later ones added. Entries arrive in plan
  order and leave in reverse, so these are the last.
*/
extern void c_hooks_forget(CHooks *hooks, uint32 entry);

/* ---------------------------------------------------------------------------- */
/* SESSION                                                                       */
/* ---------------------------------------------------------------------------- */

/* Summary: TRUE when the session was to load the package and did not. */
extern boolean c_session_package_is_left_out(const ConcordiaSession *session, const char *identifier);

/* ---------------------------------------------------------------------------- */
/* TRUST                                                                         */
/* ---------------------------------------------------------------------------- */

/*
Summary: holds a manifest's signature against the trust. out_fault is NULL when
  the package is trusted; signature is NULL when there is no concordia.sig.
*/
extern NEXUS_NODISCARD NexusError *c_trust_signature_check(NexusDataArena *arena, const ConcordiaTrust *trust, const char *identifier,
                                                           const byte *manifest, uint_large manifest_size, const byte *signature,
                                                           uint_large signature_size, const char **out_fault);

/* ---------------------------------------------------------------------------- */
/* PACKAGE                                                                       */
/* ---------------------------------------------------------------------------- */

/*
Summary: reads and verifies the package in a directory. What is wrong with the
  package is in out_verification; an error is an unreadable directory or I/O.
  A NULL trust reads a local package: no signature and no hash is held against
  it, and one with a binary is refused.
*/
extern NEXUS_NODISCARD NexusError *c_package_verify(NexusDataArena *arena, const NexusPath *directory, const ConcordiaTrust *trust,
                                                    CVerification *out_verification);

/*
Summary: verifies a package the application supplies, which has no files: its
  manifest, and patches_json (may be NULL) kept as its one patch file, both
  copied into the arena.
*/
extern void c_package_memory_verify(NexusDataArena *arena, const char *manifest_json, const char *patches_json, CVerification *out_verification);

/* ---------------------------------------------------------------------------- */
/* PROFILE                                                                       */
/* ---------------------------------------------------------------------------- */

/* Summary: TRUE when the profile has an override of kind on subject, and on other when that is not NULL. */
extern boolean c_profile_override_check(const ConcordiaProfile *profile, ConcordiaOverrideKind kind, const char *subject, const char *other);

/* ---------------------------------------------------------------------------- */
/* PLAN: the rules of a plan that a proposal holds its choices to                */
/* ---------------------------------------------------------------------------- */

/*
Summary: TRUE when the profile ignores the incompatibility at this version. The
  override's "other" is one version or a range, or NULL for every version. An
  exclusive name has no version, NULL, so any of the name's overrides takes it.
*/
extern boolean c_plan_ignored_check(const ConcordiaProfile *profile, const char *incompatibility, const NexusSemanticVersion *version);

/*
Summary: TRUE when the package's "resolves" takes the incompatibility at this
  version. An exclusive name has no version, NULL, so any range takes it.
*/
extern boolean c_plan_resolves_check(const ConcordiaPackage *package, const char *incompatibility, const NexusSemanticVersion *version);
