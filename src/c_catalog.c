#include <nexus.h>

#include "../concordia.h"
#include "./c_internal.h"

#define C_CATALOG_VERSION "version "
#define C_CATALOG_IN      " in "
#define C_CATALOG_IGNORED " is ignored and the copy in "
#define C_CATALOG_KEPT    " is kept"
#define C_CATALOG_MEMORY  "memory"

struct ConcordiaCatalog {
  NexusDataArena *arena;

  CPackage **packages;
  uint32     package_count;
  uint32     package_capacity;

  ConcordiaIssue *issues;
  uint32          issue_count;
  uint32          issue_capacity;
};

static void c_catalog_issue_add(ConcordiaCatalog *catalog, ConcordiaIssueKind kind, const char *package, const char *detail) {
  ConcordiaIssue issue;

  nexus_memory_bytes_clear(&issue, NEXUS_SIZEOF(issue));
  issue.kind    = kind;
  issue.package = package;
  issue.detail  = detail;
  c_list_append(catalog->arena, (void **)&catalog->issues, &catalog->issue_count, &catalog->issue_capacity, &issue, NEXUS_SIZEOF(issue));
}

/* Summary: says which copy of a version is ignored and which is kept. */
static const char *c_catalog_duplicate_describe(NexusDataArena *arena, const ConcordiaPackage *kept, const ConcordiaPackage *ignored) {
  const char *described;

  described = c_text_join(arena, C_CATALOG_VERSION, nexus_json_member_text_get(ignored->manifest, C_MEMBER_VERSION), C_CATALOG_IN);
  described = c_text_join(arena, described, ignored->directory != NULL ? ignored->directory : C_CATALOG_MEMORY, C_CATALOG_IGNORED);

  return c_text_join(arena, described, kept->directory != NULL ? kept->directory : C_CATALOG_MEMORY, C_CATALOG_KEPT);
}

/*
Summary: adds what one verification found: the package, or an issue under name
  for why there is none, which a second copy of a version is too.
*/
static void c_catalog_admit(ConcordiaCatalog *catalog, const CVerification *verification, const char *name) {
  const ConcordiaPackage *added;
  uint32                  i;

  if (verification->package == NULL) {
    c_catalog_issue_add(catalog, verification->kind, name, verification->detail);

    return;
  }

  added = &verification->package->package;

  for (i = 0U; i < catalog->package_count; i++) {
    const ConcordiaPackage *kept = &catalog->packages[i]->package;

    if (kept->version == added->version && nexus_strings_string_equals(kept->identifier, added->identifier)) {
      c_catalog_issue_add(catalog, CIK_DUPLICATE, added->identifier, c_catalog_duplicate_describe(catalog->arena, kept, added));

      return;
    }
  }

  c_list_append(catalog->arena, (void **)&catalog->packages, &catalog->package_count, &catalog->package_capacity,
                (const void *)&verification->package, NEXUS_SIZEOF(CPackage *));
}

ConcordiaCatalog *concordia_catalog_create(NexusDataArena *arena) {
  ConcordiaCatalog *catalog;

  NEXUS_PROGRAM_PRECONDITION(arena != NULL, "concordia_catalog_create: NULL arena");

  catalog        = (ConcordiaCatalog *)nexus_data_arena_allocate(arena, NEXUS_SIZEOF(*catalog));
  catalog->arena = arena;

  return catalog;
}

/* Summary: verifies one directory and adds what is found; a NULL trust reads it as a local package. */
static NexusError *c_catalog_verify_admit(ConcordiaCatalog *catalog, const NexusPath *directory, const ConcordiaTrust *trust) {
  NexusError   *error;
  CVerification verification;

  error = c_package_verify(catalog->arena, directory, trust, &verification);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  c_catalog_admit(catalog, &verification,
                  verification.identifier != NULL ? verification.identifier : c_text_join(catalog->arena, "", directory->buffer, ""));

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/* Summary: verifies each subdirectory, in name order, up to the first error. */
static NexusError *c_catalog_subdirectories_admit(ConcordiaCatalog *catalog, const NexusPath *directory, const ConcordiaTrust *trust) {
  NexusDataArena scratch;
  NexusPath      package_path;
  CFiles         entries;
  NexusError    *error;
  uint32         i;

  nexus_data_arena_initialize(&scratch);
  error = c_files_collect(&scratch, directory, FALSE, &entries);

  for (i = 0U; error->code == GLOBAL_NEXUS_ERROR_SUCCESS && i < entries.count; i++) {
    if (entries.items[i].type == NPT_DIRECTORY) {
      package_path = *directory;
      nexus_filesystem_path_join(&package_path, entries.items[i].path);
      error = c_catalog_verify_admit(catalog, &package_path, trust);
    }
  }

  nexus_data_arena_release(&scratch);

  return error;
}

/* Summary: asserts what every call that takes a trust requires of it. */
static void c_catalog_trust_check(const ConcordiaTrust *trust) {
  uint32 i;

  NEXUS_PROGRAM_PRECONDITION(trust != NULL && (trust->signer_count == 0U || trust->signers != NULL), "concordia_catalog: NULL trust or signers");

  for (i = 0U; i < trust->signer_count; i++) {
    NEXUS_PROGRAM_PRECONDITION(trust->signers[i].identifiers != NULL && trust->signers[i].identifiers[0] != '\0',
                               "concordia_catalog: a signer without identifiers");
  }
}

NexusError *concordia_catalog_package_add(ConcordiaCatalog *catalog, const NexusPath *directory, const ConcordiaTrust *trust) {
  NEXUS_PROGRAM_PRECONDITION(catalog != NULL && directory != NULL, "concordia_catalog_package_add: NULL argument");
  c_catalog_trust_check(trust);

  return c_catalog_verify_admit(catalog, directory, trust);
}

NexusError *concordia_catalog_directory_add(ConcordiaCatalog *catalog, const NexusPath *directory, const ConcordiaTrust *trust) {
  NEXUS_PROGRAM_PRECONDITION(catalog != NULL && directory != NULL, "concordia_catalog_directory_add: NULL argument");
  c_catalog_trust_check(trust);

  return c_catalog_subdirectories_admit(catalog, directory, trust);
}

NexusError *concordia_catalog_local_add(ConcordiaCatalog *catalog, const NexusPath *directory) {
  NEXUS_PROGRAM_PRECONDITION(catalog != NULL && directory != NULL, "concordia_catalog_local_add: NULL argument");

  return c_catalog_subdirectories_admit(catalog, directory, NULL);
}

NexusError *concordia_catalog_memory_add(ConcordiaCatalog *catalog, const char *manifest_json, const char *patches_json) {
  CVerification verification;

  NEXUS_PROGRAM_PRECONDITION(catalog != NULL && manifest_json != NULL, "concordia_catalog_memory_add: NULL argument");

  c_package_memory_verify(catalog->arena, manifest_json, patches_json, &verification);
  c_catalog_admit(catalog, &verification, verification.identifier != NULL ? verification.identifier : C_CATALOG_MEMORY);

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

uint32 concordia_catalog_package_count(const ConcordiaCatalog *catalog) {
  NEXUS_PROGRAM_PRECONDITION(catalog != NULL, "concordia_catalog_package_count: NULL catalog");

  return catalog->package_count;
}

const ConcordiaPackage *concordia_catalog_package_get(const ConcordiaCatalog *catalog, uint32 index) {
  NEXUS_PROGRAM_PRECONDITION(catalog != NULL && index < catalog->package_count, "concordia_catalog_package_get: no such package");

  return &catalog->packages[index]->package;
}

const ConcordiaPackage *concordia_catalog_package_find(const ConcordiaCatalog *catalog, const char *identifier, const char *version) {
  const ConcordiaPackage *found  = NULL;
  NexusSemanticVersion    wanted = 0U;
  uint32                  i;

  NEXUS_PROGRAM_PRECONDITION(catalog != NULL && identifier != NULL, "concordia_catalog_package_find: NULL argument");

  if (version != NULL && !c_version_parse(version, &wanted)) {
    return NULL;
  }

  for (i = 0U; i < catalog->package_count; i++) {
    const ConcordiaPackage *package = &catalog->packages[i]->package;

    if (!nexus_strings_string_equals(package->identifier, identifier) || (version != NULL && package->version != wanted)) {
      continue;
    }

    if (found == NULL || package->version > found->version) {
      found = package;
    }
  }

  return found;
}

ConcordiaIssues concordia_catalog_issues_get(const ConcordiaCatalog *catalog) {
  ConcordiaIssues issues;

  NEXUS_PROGRAM_PRECONDITION(catalog != NULL, "concordia_catalog_issues_get: NULL catalog");

  issues.items = catalog->issues;
  issues.count = catalog->issue_count;

  return issues;
}
