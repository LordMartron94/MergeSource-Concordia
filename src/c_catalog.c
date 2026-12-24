#include <nexus.h>

#include "../concordia.h"
#include "./c_internal.h"

struct ConcordiaCatalog {
  NexusDataArena *arena;

  CPackage **packages;
  uint32     package_count;
  uint32     package_capacity;

  ConcordiaIssue *issues;
  uint32          issue_count;
  uint32          issue_capacity;
};

ConcordiaCatalog *concordia_catalog_create(NexusDataArena *arena) {
  ConcordiaCatalog *catalog;

  NEXUS_PROGRAM_PRECONDITION(arena != NULL, "concordia_catalog_create: NULL arena");

  catalog        = (ConcordiaCatalog *)nexus_data_arena_allocate(arena, NEXUS_SIZEOF(*catalog));
  catalog->arena = arena;

  return catalog;
}

NexusError *concordia_catalog_package_add(ConcordiaCatalog *catalog, const NexusPath *directory, const ConcordiaTrust *trust) {
  NexusError    *error;
  CVerification  verification;
  ConcordiaIssue issue;

  NEXUS_PROGRAM_PRECONDITION(catalog != NULL && directory != NULL && trust != NULL, "concordia_catalog_package_add: NULL argument");

  error = c_package_verify(catalog->arena, directory, trust, &verification);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  if (verification.package == NULL) {
    nexus_memory_bytes_clear(&issue, NEXUS_SIZEOF(issue));
    issue.kind    = verification.kind;
    issue.package = verification.identifier != NULL ? verification.identifier : c_text_join(catalog->arena, "", directory->buffer, "");
    issue.detail  = verification.detail;
    c_list_append(catalog->arena, (void **)&catalog->issues, &catalog->issue_count, &catalog->issue_capacity, &issue, NEXUS_SIZEOF(issue));

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  c_list_append(catalog->arena, (void **)&catalog->packages, &catalog->package_count, &catalog->package_capacity, &verification.package,
                NEXUS_SIZEOF(verification.package));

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

ConcordiaIssues concordia_catalog_issues_get(const ConcordiaCatalog *catalog) {
  ConcordiaIssues issues;

  NEXUS_PROGRAM_PRECONDITION(catalog != NULL, "concordia_catalog_issues_get: NULL catalog");

  issues.items = catalog->issues;
  issues.count = catalog->issue_count;

  return issues;
}
