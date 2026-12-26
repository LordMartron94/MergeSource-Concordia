#include <nexus.h>

#include "../concordia.h"
#include "./c_internal.h"

#define C_CATALOG_MEMORY "memory"

/* One added package as it was last read, which a reload reads again. */
typedef struct CSource {
  const char           *directory; /* resolved; NULL for a package from memory */
  const ConcordiaTrust *trust;     /* the catalog's copy; NULL for a local or memory package */
  const char           *name;      /* the identifier, else what its issue calls it */
  boolean               is_link;   /* a link in an added directory: directory is the link's own path */
  CVerification         found;
  CVerification         reread; /* what a reload read, taken once every source could be read */
} CSource;

struct ConcordiaCatalog {
  NexusDataArena *arena;

  NexusDataList *sources; /* CSource, in the order of adding */

  /* Both follow from the sources. */
  NexusDataList *packages; /* CPackage * */
  NexusDataList *issues;   /* ConcordiaIssue */
};

static void c_catalog_issue_add(ConcordiaCatalog *catalog, ConcordiaIssueKind kind, const char *package, const char *detail) {
  ConcordiaIssue issue = c_issue_create(kind, package, NULL, detail);

  (void)nexus_data_list_append(catalog->issues, &issue);
}

/* Summary: starts both lists that follow from the sources anew; the ones handed out stay in the arena. */
static void c_catalog_lists_create(ConcordiaCatalog *catalog) {
  catalog->packages = nexus_data_list_create_in_arena(catalog->arena, NEXUS_SIZEOF(CPackage *), 0U);
  catalog->issues   = nexus_data_list_create_in_arena(catalog->arena, NEXUS_SIZEOF(ConcordiaIssue), 0U);
}

static const ConcordiaPackage *c_catalog_package_at(const ConcordiaCatalog *catalog, uint_large index) {
  return &((const CPackage *)nexus_data_list_pointer_at(catalog->packages, index))->package;
}

/* Summary: says which copy of a version is ignored and which is kept. */
static const char *c_catalog_duplicate_describe(NexusDataArena *arena, const ConcordiaPackage *kept, const ConcordiaPackage *ignored) {
  return nexus_data_arena_string_format(
      arena, "version %s in %s is ignored and the copy in %s is kept", nexus_json_member_text_get(ignored->manifest, C_MEMBER_VERSION),
      ignored->directory != NULL ? ignored->directory : C_CATALOG_MEMORY, kept->directory != NULL ? kept->directory : C_CATALOG_MEMORY);
}

/*
Summary: adds what one verification found: the package, or an issue under name
  for why there is none, which a second copy of a version is too.
*/
static void c_catalog_admit(ConcordiaCatalog *catalog, const CVerification *verification, const char *name) {
  const ConcordiaPackage *added;
  uint_large              i;

  if (verification->package == NULL) {
    c_catalog_issue_add(catalog, verification->kind, name, verification->detail);

    return;
  }

  added = &verification->package->package;

  for (i = 0U; i < nexus_data_list_length_get(catalog->packages); i++) {
    const ConcordiaPackage *kept = c_catalog_package_at(catalog, i);

    if (kept->version == added->version && nexus_strings_string_equals(kept->identifier, added->identifier)) {
      c_catalog_issue_add(catalog, CIK_DUPLICATE, added->identifier, c_catalog_duplicate_describe(catalog->arena, kept, added));

      return;
    }
  }

  (void)nexus_data_list_append_pointer(catalog->packages, verification->package);
}

/* Summary: keeps a source and adds what it found. */
static void c_catalog_source_add(ConcordiaCatalog *catalog, const CSource *source) {
  (void)nexus_data_list_append(catalog->sources, source);
  c_catalog_admit(catalog, &source->found, source->name);
}

/* Summary: a copy of the trust, which outlives the caller's. */
static const ConcordiaTrust *c_catalog_trust_copy(NexusDataArena *arena, const ConcordiaTrust *trust) {
  ConcordiaTrust *copy    = (ConcordiaTrust *)nexus_data_arena_allocate(arena, NEXUS_SIZEOF(*copy));
  NexusDataList  *signers = nexus_data_list_create_in_arena(arena, NEXUS_SIZEOF(ConcordiaSigner), trust->signer_count);
  uint32          i;

  for (i = 0U; i < trust->signer_count; i++) {
    ConcordiaSigner signer = trust->signers[i];

    signer.identifiers = nexus_data_arena_string_copy(arena, signer.identifiers);
    (void)nexus_data_list_append(signers, &signer);
  }

  *copy         = *trust;
  copy->signers = (const ConcordiaSigner *)nexus_data_list_data_get_const(signers);

  return copy;
}

ConcordiaCatalog *concordia_catalog_create(NexusDataArena *arena) {
  ConcordiaCatalog *catalog;

  NEXUS_PROGRAM_PRECONDITION(arena != NULL, "concordia_catalog_create: NULL arena");

  catalog          = (ConcordiaCatalog *)nexus_data_arena_allocate(arena, NEXUS_SIZEOF(*catalog));
  catalog->arena   = arena;
  catalog->sources = nexus_data_list_create_in_arena(arena, NEXUS_SIZEOF(CSource), 0U);
  c_catalog_lists_create(catalog);

  return catalog;
}

/* Summary: verifies one directory and adds what is found; a NULL trust reads it as a local package. */
static NexusError *c_catalog_verify_admit(ConcordiaCatalog *catalog, const NexusPath *directory, const ConcordiaTrust *trust) {
  NexusError *error;
  NexusPath   resolved;
  CSource     source;

  error = nexus_filesystem_path_resolve(directory, &resolved);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = c_package_verify(catalog->arena, &resolved, trust, &source.found);
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  source.is_link   = FALSE;
  source.directory = nexus_data_arena_string_copy(catalog->arena, resolved.buffer);
  source.trust     = trust;
  source.name      = source.found.identifier != NULL ? source.found.identifier : nexus_data_arena_string_copy(catalog->arena, directory->buffer);
  c_catalog_source_add(catalog, &source);

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/* Summary: refuses a link to a directory; one to anything else is passed over. */
static NexusError *c_catalog_link_admit(ConcordiaCatalog *catalog, const NexusPath *path, const ConcordiaTrust *trust) {
  CSource     source;
  NexusPath   target;
  NexusError *error;
  boolean     is_directory = FALSE;

  /* A link that leads nowhere is no directory's. */
  if (nexus_filesystem_path_resolve(path, &target)->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  error = nexus_filesystem_path_is_directory(&target, &is_directory);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS || !is_directory) {
    return error;
  }

  nexus_memory_bytes_clear(&source, NEXUS_SIZEOF(source));
  source.directory    = nexus_data_arena_string_copy(catalog->arena, path->buffer);
  source.name         = source.directory;
  source.trust        = trust;
  source.is_link      = TRUE;
  source.found.kind   = CIK_REJECTED_MANIFEST;
  source.found.detail = "it is a link to a directory, which is not followed";
  c_catalog_source_add(catalog, &source);

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/* Summary: verifies each subdirectory, in name order, up to the first error. */
static NexusError *c_catalog_subdirectories_admit(ConcordiaCatalog *catalog, const NexusPath *directory, const ConcordiaTrust *trust) {
  NexusDataArena scratch;
  NexusDataList *entries = NULL;
  NexusPath      package_path;
  NexusError    *error;
  uint_large     i;

  nexus_data_arena_initialize(&scratch);
  error = nexus_filesystem_directory_entries_collect(&scratch, directory, FALSE, &entries);

  for (i = 0U; error->code == GLOBAL_NEXUS_ERROR_SUCCESS && i < nexus_data_list_length_get(entries); i++) {
    const NexusFilesystemEntry *entry = (const NexusFilesystemEntry *)nexus_data_list_at_const(entries, i);

    if (entry->type != NPT_DIRECTORY && entry->type != NPT_SYMLINK) {
      continue;
    }

    package_path = nexus_filesystem_path_create_joined(directory, entry->path);
    error =
        entry->type == NPT_DIRECTORY ? c_catalog_verify_admit(catalog, &package_path, trust) : c_catalog_link_admit(catalog, &package_path, trust);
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

  return c_catalog_verify_admit(catalog, directory, c_catalog_trust_copy(catalog->arena, trust));
}

NexusError *concordia_catalog_directory_add(ConcordiaCatalog *catalog, const NexusPath *directory, const ConcordiaTrust *trust) {
  NEXUS_PROGRAM_PRECONDITION(catalog != NULL && directory != NULL, "concordia_catalog_directory_add: NULL argument");
  c_catalog_trust_check(trust);

  return c_catalog_subdirectories_admit(catalog, directory, c_catalog_trust_copy(catalog->arena, trust));
}

NexusError *concordia_catalog_local_add(ConcordiaCatalog *catalog, const NexusPath *directory) {
  NEXUS_PROGRAM_PRECONDITION(catalog != NULL && directory != NULL, "concordia_catalog_local_add: NULL argument");

  return c_catalog_subdirectories_admit(catalog, directory, NULL);
}

NexusError *concordia_catalog_memory_add(ConcordiaCatalog *catalog, const char *manifest_json, const char *patches_json) {
  CSource source;

  NEXUS_PROGRAM_PRECONDITION(catalog != NULL && manifest_json != NULL, "concordia_catalog_memory_add: NULL argument");

  c_package_memory_verify(catalog->arena, manifest_json, patches_json, &source.found);
  source.is_link   = FALSE;
  source.directory = NULL;
  source.trust     = NULL;
  source.name      = source.found.identifier != NULL ? source.found.identifier : C_CATALOG_MEMORY;
  c_catalog_source_add(catalog, &source);

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *concordia_catalog_package_reload(ConcordiaCatalog *catalog, const char *identifier) {
  NexusPath   directory;
  NexusError *error;
  boolean     is_known = FALSE;
  uint_large  i;

  NEXUS_PROGRAM_PRECONDITION(catalog != NULL && identifier != NULL, "concordia_catalog_package_reload: NULL argument");

  /* All are read before any is replaced, so that an error changes nothing. */
  for (i = 0U; i < nexus_data_list_length_get(catalog->sources); i++) {
    CSource *source = (CSource *)nexus_data_list_at(catalog->sources, i);

    source->reread = source->found;

    if (!nexus_strings_string_equals(source->name, identifier)) {
      continue;
    }

    is_known = TRUE;

    if (source->directory == NULL) {
      continue;
    }

    directory = nexus_filesystem_path_create(source->directory);

    /* A link stays refused until a directory has taken its place. */
    if (source->is_link) {
      boolean is_link = FALSE;

      error = nexus_filesystem_path_is_symlink(&directory, &is_link);

      if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
        return error;
      }

      if (is_link) {
        continue;
      }
    }

    error = c_package_verify(catalog->arena, &directory, source->trust, &source->reread);

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }
  }

  if (!is_known) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_CONCORDIA_LIBRARY_UNKNOWN_PACKAGE, "the catalog has no package '%s' to reload", identifier);
  }

  c_catalog_lists_create(catalog);

  for (i = 0U; i < nexus_data_list_length_get(catalog->sources); i++) {
    CSource *source = (CSource *)nexus_data_list_at(catalog->sources, i);

    source->found = source->reread;

    /* A package that no longer says who it is keeps the name it had. */
    if (source->found.identifier != NULL) {
      source->name = source->found.identifier;
    }

    c_catalog_admit(catalog, &source->found, source->name);
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

uint32 concordia_catalog_package_count(const ConcordiaCatalog *catalog) {
  NEXUS_PROGRAM_PRECONDITION(catalog != NULL, "concordia_catalog_package_count: NULL catalog");

  return (uint32)nexus_data_list_length_get(catalog->packages);
}

const ConcordiaPackage *concordia_catalog_package_get(const ConcordiaCatalog *catalog, uint32 index) {
  NEXUS_PROGRAM_PRECONDITION(catalog != NULL && index < nexus_data_list_length_get(catalog->packages),
                             "concordia_catalog_package_get: no such package");

  return c_catalog_package_at(catalog, index);
}

const ConcordiaPackage *concordia_catalog_package_find(const ConcordiaCatalog *catalog, const char *identifier, const char *version) {
  const ConcordiaPackage *found  = NULL;
  NexusSemanticVersion    wanted = 0U;
  uint_large              i;

  NEXUS_PROGRAM_PRECONDITION(catalog != NULL && identifier != NULL, "concordia_catalog_package_find: NULL argument");

  if (version != NULL && !c_version_parse(version, &wanted)) {
    return NULL;
  }

  for (i = 0U; i < nexus_data_list_length_get(catalog->packages); i++) {
    const ConcordiaPackage *package = c_catalog_package_at(catalog, i);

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

  issues.items = (const ConcordiaIssue *)nexus_data_list_data_get_const(catalog->issues);
  issues.count = (uint32)nexus_data_list_length_get(catalog->issues);

  return issues;
}

NexusDataArena *c_catalog_arena_get(const ConcordiaCatalog *catalog) {
  return catalog->arena;
}
