#include <nexus.h>

#include "../concordia.h"
#include "./c_internal.h"

/* A file the manifest lists. The path comes first, for c_path_compare. */
typedef struct CListed {
  const char *path;
  byte        digest[NEXUS_HASH_SHA256_SIZE];
} CListed;

/* Summary: hashes each file and holds it against the list, both sorted by path. */
static NexusError *c_package_files_verify(NexusDataArena *arena, const NexusPath *directory, const CFiles *files, const NexusJson *listed_files,
                                          CPackage *package, const char **out_fault) {
  NexusDataArena scratch;
  NexusDataArray view;
  NexusError    *error;
  CListed       *listed;
  byte           digest[NEXUS_HASH_SHA256_SIZE];
  byte          *bytes;
  uint_large     size;
  uint32         listed_count = listed_files == NULL ? 0U : listed_files->count;
  uint32         next         = 0U;
  uint32         patch;
  uint32         i;
  int32          order;

  *out_fault = NULL;
  listed     = (CListed *)nexus_data_arena_allocate(arena, (uint_large)listed_count * NEXUS_SIZEOF(*listed));

  for (i = 0U; i < listed_count; i++) {
    listed[i].path = listed_files->keys[i];

    if (!nexus_hash_digest_parse(listed_files->items[i]->text, listed[i].digest, sizeof(listed[i].digest))) {
      NEXUS_PROGRAM_PANIC("\"%s\" passed the manifest check without a digest", listed[i].path);
    }
  }

  if (listed_count > 1U) {
    view = nexus_data_array_view_create(listed, NEXUS_SIZEOF(listed[0]), listed_count);
    nexus_data_array_sort(&view, c_path_compare, NULL);
  }

  for (i = 0U; i < files->count; i++) {
    if (files->items[i].type != NPT_FILE || nexus_strings_string_equals(files->items[i].path, C_MANIFEST_FILE) ||
        nexus_strings_string_equals(files->items[i].path, C_SIGNATURE_FILE)) {
      continue;
    }

    order = next < listed_count ? c_path_compare(&files->items[i].path, &listed[next].path, NULL) : -1;

    if (order < 0) {
      *out_fault = c_text_join(arena, "\"", files->items[i].path, "\" is not listed in \"files\"");

      return NEXUS_PROGRAM_ERROR_SUCCESS();
    }

    if (order > 0) {
      break;
    }

    nexus_data_arena_initialize(&scratch);
    error = c_files_read(&scratch, directory, listed[next].path, &bytes, &size);

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      error = nexus_hash_sha256(bytes, size, digest);
    }

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      nexus_data_arena_release(&scratch);

      return error;
    }

    for (patch = 0U; patch < package->patch_count; patch++) {
      if (nexus_strings_string_equals(package->patches[patch].path, listed[next].path)) {
        package->patches[patch].text = nexus_data_arena_text_copy(arena, (const char *)bytes, size);
        package->patches[patch].size = size;
      }
    }

    nexus_data_arena_release(&scratch);

    if (!nexus_memory_bytes_equal(digest, listed[next].digest, sizeof(digest))) {
      *out_fault = c_text_join(arena, "\"", listed[next].path, "\" differs from its hash");

      return NEXUS_PROGRAM_ERROR_SUCCESS();
    }

    next++;
  }

  if (next < listed_count) {
    *out_fault = c_text_join(arena, "\"", listed[next].path, "\" is missing");
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *c_package_verify(NexusDataArena *arena, const NexusPath *directory, const ConcordiaTrust *trust, CVerification *out_verification) {
  NexusError      *error;
  NexusPath        resolved;
  CFiles           files;
  const NexusJson *manifest;
  const NexusJson *listed;
  const NexusJson *patches;
  const char      *fault;
  CPackage        *package;
  byte            *bytes        = NULL;
  uint_large       size         = 0U;
  boolean          has_manifest = FALSE;
  uint32           i;

  (void)trust;
  nexus_memory_bytes_clear(out_verification, NEXUS_SIZEOF(*out_verification));
  out_verification->kind = CIK_REJECTED_MANIFEST;

  error = nexus_filesystem_path_resolve(directory, &resolved);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = c_files_collect(arena, &resolved, TRUE, &files);
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  for (i = 0U; i < files.count; i++) {
    if (files.items[i].type == NPT_SYMLINK) {
      out_verification->detail = c_text_join(arena, "\"", files.items[i].path, "\" is a link");

      return NEXUS_PROGRAM_ERROR_SUCCESS();
    }

    if (files.items[i].type != NPT_FILE && files.items[i].type != NPT_DIRECTORY) {
      out_verification->detail = c_text_join(arena, "\"", files.items[i].path, "\" is not a regular file");

      return NEXUS_PROGRAM_ERROR_SUCCESS();
    }

    has_manifest = has_manifest || (files.items[i].type == NPT_FILE && nexus_strings_string_equals(files.items[i].path, C_MANIFEST_FILE));
  }

  if (!has_manifest) {
    out_verification->detail = "there is no concordia.json";

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  error = c_files_read(arena, &resolved, C_MANIFEST_FILE, &bytes, &size);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  error = nexus_json_parse(arena, (const char *)bytes, size, &manifest);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    out_verification->detail = c_text_join(arena, "concordia.json is not valid JSON (", error->message, ")");

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  out_verification->identifier = nexus_json_member_text_get(manifest, "id");
  fault                        = c_manifest_check(arena, manifest);

  if (fault != NULL) {
    out_verification->detail = fault;

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  listed = nexus_json_member_get(manifest, "files");
  fault  = c_manifest_references_check(arena, manifest, listed == NULL ? NULL : listed->keys, listed == NULL ? 0U : listed->count);

  if (fault != NULL) {
    out_verification->detail = fault;

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  package                     = (CPackage *)nexus_data_arena_allocate(arena, NEXUS_SIZEOF(*package));
  package->package.identifier = out_verification->identifier;
  package->package.name       = nexus_json_member_text_get(manifest, "name");
  package->package.directory  = nexus_data_arena_text_copy(arena, resolved.buffer, resolved.path_length);
  package->package.has_binary = nexus_json_member_get(manifest, "binary") != NULL;
  package->package.manifest   = manifest;
  (void)c_version_parse(nexus_json_member_text_get(manifest, "version"), &package->package.version);

  patches              = nexus_json_member_get(manifest, "patches");
  package->patch_count = patches == NULL ? 0U : patches->count;
  package->patches     = (CPatch *)nexus_data_arena_allocate(arena, (uint_large)package->patch_count * NEXUS_SIZEOF(*package->patches));

  for (i = 0U; i < package->patch_count; i++) {
    package->patches[i].path = patches->items[i]->text;
  }

  error = c_package_files_verify(arena, &resolved, &files, listed, package, &fault);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  if (fault != NULL) {
    out_verification->detail = fault;

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  out_verification->package = package;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}
