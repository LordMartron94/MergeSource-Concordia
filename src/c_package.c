#include <nexus.h>
#include <proteus.h>

#include "../concordia.h"
#include "./c_internal.h"

/* The new, empty local package that concordia_package_local_create writes. */
#define C_LOCAL_PATCH_DIRECTORY "patches"
#define C_LOCAL_PATCH_FILE      C_LOCAL_PATCH_DIRECTORY "/local.json"
#define C_LOCAL_PATCH_EMPTY     "[]"
#define C_LOCAL_VERSION         "1.0.0"

/* Summary: parses a manifest and checks its form; NULL when it is refused. */
static const NexusJson *c_package_manifest_parse(NexusDataArena *arena, const char *text, uint_large size, CVerification *out_verification) {
  const NexusJson *manifest;
  const char      *fault;
  NexusError      *error;

  error = nexus_json_parse(arena, text, size, &manifest);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    out_verification->detail = nexus_data_arena_string_format(arena, "concordia.json is not valid JSON (%s)", error->message);

    return NULL;
  }

  out_verification->identifier = nexus_json_member_text_get(manifest, C_MEMBER_ID);

  /* An empty identifier names nothing in an issue. */
  if (out_verification->identifier != NULL && out_verification->identifier[0] == '\0') {
    out_verification->identifier = NULL;
  }

  fault = c_manifest_check(arena, manifest);

  if (fault != NULL) {
    out_verification->detail = fault;

    return NULL;
  }

  return manifest;
}

/* Summary: the package a checked manifest describes, with no directory, signature or patches. */
static CPackage *c_package_create(NexusDataArena *arena, const NexusJson *manifest) {
  CPackage *package = (CPackage *)nexus_data_arena_allocate(arena, NEXUS_SIZEOF(*package));

  package->package.identifier = nexus_json_member_text_get(manifest, C_MEMBER_ID);
  package->package.name       = nexus_json_member_text_get(manifest, C_MEMBER_NAME);
  package->package.has_binary = nexus_json_member_get(manifest, C_MEMBER_BINARY) != NULL;
  package->package.manifest   = manifest;
  package->package.directory  = NULL;
  package->package.is_signed  = FALSE;
  package->patches            = nexus_data_list_create_in_arena(arena, NEXUS_SIZEOF(CPatch), 0U);
  (void)c_version_parse(nexus_json_member_text_get(manifest, C_MEMBER_VERSION), &package->package.version);

  return package;
}

/* A file the manifest lists. The path comes first, for nexus_strings_string_pointer_compare. */
typedef struct CListed {
  const char *path;
  byte        digest[NEXUS_HASH_SHA256_SIZE];
} CListed;

/* Summary: TRUE for a file that a manifest lists: not the manifest or its signature. */
static boolean c_package_file_is_content(const NexusFilesystemEntry *file) {
  return file->type == NPT_FILE && !nexus_strings_string_equals(file->path, C_MANIFEST_FILE) &&
         !nexus_strings_string_equals(file->path, C_SIGNATURE_FILE);
}

/* Summary: keeps the patch files of a local package as they are now. */
static NexusError *c_package_local_patches_read(NexusDataArena *arena, const NexusPath *directory, CPackage *package) {
  NexusError *error;
  byte       *bytes;
  uint_large  i;

  for (i = 0U; i < nexus_data_list_length_get(package->patches); i++) {
    CPatch *patch = (CPatch *)nexus_data_list_at(package->patches, i);

    error = nexus_filesystem_bytes_read_beneath(arena, directory, patch->path, &bytes, &patch->size);

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }

    patch->text = (const char *)bytes;
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/*
Summary: what a local package's manifest names that it may not or does not
  hold, or NULL. Its "files" are not read.
*/
static const char *c_package_local_check(NexusDataArena *arena, const NexusJson *manifest, const NexusDataList *files) {
  NexusDataList *present;
  uint_large     i;

  if (nexus_json_member_get(manifest, C_MEMBER_BINARY) != NULL) {
    return "a local package holds data only, and this one names a binary";
  }

  present = nexus_data_list_create_in_arena(arena, NEXUS_SIZEOF(const char *), 0U);

  for (i = 0U; i < nexus_data_list_length_get(files); i++) {
    const NexusFilesystemEntry *file = (const NexusFilesystemEntry *)nexus_data_list_at_const(files, i);

    if (c_package_file_is_content(file)) {
      (void)nexus_data_list_append_pointer(present, file->path);
    }
  }

  return c_manifest_references_check(arena, manifest, (const char *const *)nexus_data_list_data_get_const(present),
                                     (uint32)nexus_data_list_length_get(present));
}

/* Summary: reads a file of a package into the arena, with its SHA-256. */
static NexusError *c_package_file_read(NexusDataArena *arena, const NexusPath *directory, const char *relative, byte **out_bytes,
                                       uint_large *out_size, byte out_digest[NEXUS_HASH_SHA256_SIZE]) {
  NexusError *error = nexus_filesystem_bytes_read_beneath(arena, directory, relative, out_bytes, out_size);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_hash_sha256(*out_bytes, *out_size, out_digest);
  }

  return error;
}

/* Summary: hashes each file and holds it against the list, both sorted by path. */
static NexusError *c_package_files_verify(NexusDataArena *arena, const NexusPath *directory, const NexusDataList *files,
                                          const NexusJson *listed_files, CPackage *package, const char **out_fault) {
  NexusDataArena scratch;
  NexusDataList *listed;
  NexusError    *error;
  byte           digest[NEXUS_HASH_SHA256_SIZE];
  byte          *bytes;
  uint_large     size;
  uint_large     listed_count = listed_files == NULL ? 0U : listed_files->count;
  uint_large     next         = 0U;
  uint_large     patch;
  uint_large     i;
  int32          order;

  *out_fault = NULL;
  listed     = nexus_data_list_create_in_arena(arena, NEXUS_SIZEOF(CListed), listed_count);

  for (i = 0U; i < listed_count; i++) {
    CListed file;

    file.path = listed_files->keys[i];

    if (!nexus_hash_digest_parse(listed_files->items[i]->text, file.digest, NEXUS_SIZEOF(file.digest))) {
      NEXUS_PROGRAM_PANIC("\"%s\" passed the manifest check without a digest", file.path);
    }

    (void)nexus_data_list_append(listed, &file);
  }

  nexus_data_list_sort(listed, nexus_strings_string_pointer_compare, NULL);

  for (i = 0U; i < nexus_data_list_length_get(files); i++) {
    const NexusFilesystemEntry *file = (const NexusFilesystemEntry *)nexus_data_list_at_const(files, i);
    const CListed              *expected;

    if (!c_package_file_is_content(file)) {
      continue;
    }

    expected = next < listed_count ? (const CListed *)nexus_data_list_at_const(listed, next) : NULL;
    order    = expected != NULL ? nexus_strings_string_compare(file->path, expected->path) : -1;

    if (order < 0) {
      *out_fault = nexus_data_arena_string_format(arena, "\"%s\" is not listed in \"files\"", file->path);

      return NEXUS_PROGRAM_ERROR_SUCCESS();
    }

    if (order > 0) {
      break;
    }

    nexus_data_arena_initialize(&scratch);
    error = c_package_file_read(&scratch, directory, expected->path, &bytes, &size, digest);

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      nexus_data_arena_release(&scratch);

      return error;
    }

    for (patch = 0U; patch < nexus_data_list_length_get(package->patches); patch++) {
      CPatch *kept = (CPatch *)nexus_data_list_at(package->patches, patch);

      if (nexus_strings_string_equals(kept->path, expected->path)) {
        kept->text = nexus_data_arena_text_copy(arena, (const char *)bytes, size);
        kept->size = size;
      }
    }

    nexus_data_arena_release(&scratch);

    if (!nexus_memory_bytes_equal(digest, expected->digest, NEXUS_SIZEOF(digest))) {
      *out_fault = nexus_data_arena_string_format(arena, "\"%s\" differs from its hash", expected->path);

      return NEXUS_PROGRAM_ERROR_SUCCESS();
    }

    next++;
  }

  if (next < listed_count) {
    *out_fault = nexus_data_arena_string_format(arena, "\"%s\" is missing", ((const CListed *)nexus_data_list_at_const(listed, next))->path);
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *c_package_verify(NexusDataArena *arena, const NexusPath *directory, const ConcordiaTrust *trust, CVerification *out_verification) {
  NexusError *error;
  NexusPath   resolved;

  NexusDataList *files = NULL;

  const NexusJson *manifest;
  const NexusJson *listed;
  const NexusJson *patches;
  const char      *fault;
  CPackage        *package;

  byte      *bytes          = NULL;
  byte      *signature      = NULL;
  uint_large size           = 0U;
  uint_large signature_size = 0U;
  boolean    has_manifest   = FALSE;
  boolean    has_signature  = FALSE;
  uint_large i;

  nexus_memory_bytes_clear(out_verification, NEXUS_SIZEOF(*out_verification));
  out_verification->kind = CIK_REJECTED_MANIFEST;

  error = nexus_filesystem_path_resolve(directory, &resolved);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_filesystem_directory_entries_collect(arena, &resolved, TRUE, &files);
  }

  /* A tree too deep to name is the package's fault, and not one that stops the caller. */
  if (error->code == GLOBAL_NEXUS_FILESYSTEM_ERROR_PATH_TOO_LONG) {
    out_verification->detail = "a path in it is too long";

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  for (i = 0U; i < nexus_data_list_length_get(files); i++) {
    const NexusFilesystemEntry *file = (const NexusFilesystemEntry *)nexus_data_list_at_const(files, i);

    if (file->type == NPT_SYMLINK) {
      out_verification->detail = nexus_data_arena_string_format(arena, "\"%s\" is a link", file->path);

      return NEXUS_PROGRAM_ERROR_SUCCESS();
    }

    if (file->type != NPT_FILE && file->type != NPT_DIRECTORY) {
      out_verification->detail = nexus_data_arena_string_format(arena, "\"%s\" is not a regular file", file->path);

      return NEXUS_PROGRAM_ERROR_SUCCESS();
    }

    has_manifest  = has_manifest || (file->type == NPT_FILE && nexus_strings_string_equals(file->path, C_MANIFEST_FILE));
    has_signature = has_signature || (file->type == NPT_FILE && nexus_strings_string_equals(file->path, C_SIGNATURE_FILE));
  }

  if (!has_manifest) {
    out_verification->detail = "there is no concordia.json";

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  error = nexus_filesystem_bytes_read_beneath(arena, &resolved, C_MANIFEST_FILE, &bytes, &size);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  manifest = c_package_manifest_parse(arena, (const char *)bytes, size, out_verification);

  if (manifest == NULL) {
    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  listed = nexus_json_member_get(manifest, C_MEMBER_FILES);

  if (trust == NULL) {
    fault = c_package_local_check(arena, manifest, files);
  } else {
    fault = c_manifest_references_check(arena, manifest, listed == NULL ? NULL : listed->keys, listed == NULL ? 0U : listed->count);
  }

  if (fault != NULL) {
    out_verification->detail = fault;

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  if (trust != NULL && has_signature) {
    error = nexus_filesystem_bytes_read_beneath(arena, &resolved, C_SIGNATURE_FILE, &signature, &signature_size);

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }
  }

  if (trust != NULL) {
    error = c_trust_signature_check(arena, trust, out_verification->identifier, bytes, size, signature, signature_size, &fault);

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }

    if (fault != NULL) {
      out_verification->kind   = CIK_UNTRUSTED;
      out_verification->detail = fault;

      return NEXUS_PROGRAM_ERROR_SUCCESS();
    }
  }

  package                    = c_package_create(arena, manifest);
  package->package.directory = nexus_data_arena_text_copy(arena, resolved.buffer, resolved.path_length);
  package->package.is_signed = trust != NULL && has_signature;

  patches = nexus_json_member_get(manifest, C_MEMBER_PATCHES);

  for (i = 0U; patches != NULL && i < patches->count; i++) {
    CPatch patch;

    nexus_memory_bytes_clear(&patch, NEXUS_SIZEOF(patch));
    patch.path = patches->items[i]->text;
    (void)nexus_data_list_append(package->patches, &patch);
  }

  if (trust == NULL) {
    error = c_package_local_patches_read(arena, &resolved, package);
    fault = NULL;
  } else {
    error = c_package_files_verify(arena, &resolved, files, listed, package, &fault);
  }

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

void c_package_memory_verify(NexusDataArena *arena, const char *manifest_json, const char *patches_json, CVerification *out_verification) {
  const NexusJson *manifest;
  const NexusJson *listed;
  const char      *fault;
  CPackage        *package;

  nexus_memory_bytes_clear(out_verification, NEXUS_SIZEOF(*out_verification));
  out_verification->kind = CIK_REJECTED_MANIFEST;

  manifest = c_package_manifest_parse(arena, manifest_json, nexus_strings_string_length_get(manifest_json), out_verification);

  if (manifest == NULL) {
    return;
  }

  /* There are no files, so a manifest that names one is refused. */
  fault  = c_manifest_references_check(arena, manifest, NULL, 0U);
  listed = nexus_json_member_get(manifest, C_MEMBER_FILES);

  if (fault == NULL && listed != NULL && listed->count > 0U) {
    fault = nexus_data_arena_string_format(arena, "\"%s\" is missing", listed->keys[0]);
  }

  if (fault != NULL) {
    out_verification->detail = fault;

    return;
  }

  package = c_package_create(arena, manifest);

  if (patches_json != NULL) {
    CPatch patch;

    patch.path = NULL;
    patch.size = nexus_strings_string_length_get(patches_json);
    patch.text = nexus_data_arena_text_copy(arena, patches_json, patch.size);
    (void)nexus_data_list_append(package->patches, &patch);
  }

  out_verification->package = package;
}

/*
Summary: admits the binary, which runs none of its code, and records what it
  declares. It is refused when it records another identifier or version.
*/
static NexusError *c_package_interfaces_record(ProteusRuntime *proteus, const NexusPath *directory, const NexusJson *manifest,
                                               NexusJsonWriter *writer) {
  PPluginLoaderConfiguration configuration;
  PPluginLoader             *loader;
  PPlugin                   *plugin;
  NexusSemanticVersion       version = 0U;
  NexusPath                  binary  = *directory;
  NexusError                *error;
  NexusError                *destroy_error;
  const char                *fault;

  nexus_filesystem_path_join(&binary, nexus_json_member_text_get(manifest, C_MEMBER_BINARY));
  (void)c_version_parse(nexus_json_member_text_get(manifest, C_MEMBER_VERSION), &version);

  /* Whoever seals a binary vouches for it; there is nothing to check it against. */
  nexus_memory_object_clear(configuration);
  configuration.security_policy.allow_unauthenticated = TRUE;
  loader                                              = proteus_plugin_loader_create(proteus, configuration);
  error                                               = proteus_plugin_loader_plugin_admit(loader, &binary, &plugin);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    fault = c_interfaces_identity_check(loader, plugin, nexus_json_member_text_get(manifest, C_MEMBER_ID), version);

    if (fault == NULL) {
      nexus_json_writer_key(writer, C_MEMBER_INTERFACES);
      c_interfaces_write(writer, loader, plugin);
    } else {
      error = NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_CONCORDIA_LIBRARY_REFUSED_MANIFEST, "'%s': %s", directory->buffer, fault);
    }

    destroy_error = proteus_plugin_loader_plugin_destroy(loader, plugin);

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      error = destroy_error;
    }
  }

  proteus_plugin_loader_destroy(loader);

  return error;
}

/*
Summary: writes the manifest with a fresh "files" for the walked files, hashing
  each, and "interfaces" for a binary.
*/
static NexusError *c_package_manifest_write(NexusDataArena *arena, ProteusRuntime *proteus, const NexusPath *directory, const NexusDataList *files,
                                            const NexusJson *manifest, NexusStringBuilder *builder) {
  NexusJsonWriter writer;
  NexusDataArena  scratch;
  NexusError     *error;
  byte            digest[NEXUS_HASH_SHA256_SIZE];
  char            hex[NEXUS_HASH_HEX_BUFFER_SIZE(NEXUS_HASH_SHA256_SIZE)];
  NexusDataList  *listed;
  const char     *fault;
  byte           *bytes;
  uint_large      size;
  uint_large      i;

  listed = nexus_data_list_create_in_arena(arena, NEXUS_SIZEOF(const char *), 0U);
  writer = nexus_json_writer_create(builder);
  nexus_json_writer_object_begin(&writer);

  for (i = 0U; i < manifest->count; i++) {
    /* Both are the seal's to write. */
    if (!nexus_strings_string_equals(manifest->keys[i], C_MEMBER_FILES) && !nexus_strings_string_equals(manifest->keys[i], C_MEMBER_INTERFACES)) {
      nexus_json_writer_key(&writer, manifest->keys[i]);
      nexus_json_writer_value(&writer, manifest->items[i]);
    }
  }

  nexus_json_writer_key(&writer, C_MEMBER_FILES);
  nexus_json_writer_object_begin(&writer);

  for (i = 0U; i < nexus_data_list_length_get(files); i++) {
    const NexusFilesystemEntry *file = (const NexusFilesystemEntry *)nexus_data_list_at_const(files, i);

    if (!c_package_file_is_content(file)) {
      continue;
    }

    nexus_data_arena_initialize(&scratch);
    error = c_package_file_read(&scratch, directory, file->path, &bytes, &size, digest);

    nexus_data_arena_release(&scratch);

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }

    nexus_hash_digest_format(digest, NEXUS_SIZEOF(digest), hex, NEXUS_SIZEOF(hex));
    nexus_json_writer_key(&writer, file->path);
    nexus_json_writer_string(&writer, hex);
    (void)nexus_data_list_append_pointer(listed, file->path);
  }

  nexus_json_writer_object_end(&writer);
  fault = c_manifest_references_check(arena, manifest, (const char *const *)nexus_data_list_data_get_const(listed),
                                      (uint32)nexus_data_list_length_get(listed));

  if (fault != NULL) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_CONCORDIA_LIBRARY_REFUSED_MANIFEST, "'%s': %s", directory->buffer, fault);
  }

  /* The binary is among the files, so it lies in the package. */
  if (nexus_json_member_get(manifest, C_MEMBER_BINARY) != NULL) {
    error = c_package_interfaces_record(proteus, directory, manifest, &writer);

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }
  }

  nexus_json_writer_object_end(&writer);

  return nexus_json_writer_finish(&writer);
}

/* Summary: seals within an arena that the caller releases. */
static NexusError *c_package_seal_resolved(NexusDataArena *arena, ProteusRuntime *proteus, const NexusPath *directory,
                                           const byte private_key[NEXUS_SIGNATURE_ED25519_PRIVATE_KEY_SIZE], NexusStringBuilder *builder) {
  NexusError      *error;
  NexusPath        manifest_path;
  NexusPath        signature_path;
  const NexusJson *manifest;
  const char      *fault;

  NexusDataList *files = NULL;
  NexusError    *restored;

  byte       signature[NEXUS_SIGNATURE_ED25519_SIZE];
  byte      *bytes;
  uint_large size;
  uint_large i;

  error = nexus_filesystem_directory_entries_collect(arena, directory, TRUE, &files);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  for (i = 0U; i < nexus_data_list_length_get(files); i++) {
    const NexusFilesystemEntry *file = (const NexusFilesystemEntry *)nexus_data_list_at_const(files, i);

    if (file->type != NPT_FILE && file->type != NPT_DIRECTORY) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_CONCORDIA_LIBRARY_UNSEALABLE_FILE, "'%s': \"%s\" is a link or not a regular file", directory->buffer,
                                         file->path);
    }
  }

  error = nexus_filesystem_bytes_read_beneath(arena, directory, C_MANIFEST_FILE, &bytes, &size);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  error = nexus_json_parse(arena, (const char *)bytes, size, &manifest);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return NEXUS_PROGRAM_ERRORS_WRAP(error, GLOBAL_CONCORDIA_LIBRARY_REFUSED_MANIFEST, "'%s': %s", directory->buffer,
                                     "concordia.json is not valid JSON");
  }

  fault = c_manifest_check(arena, manifest);

  if (fault == NULL && proteus == NULL && nexus_json_member_get(manifest, C_MEMBER_BINARY) != NULL) {
    fault = "a package with a binary needs a Proteus runtime to be sealed";
  }

  if (fault != NULL) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_CONCORDIA_LIBRARY_REFUSED_MANIFEST, "'%s': %s", directory->buffer, fault);
  }

  error = c_package_manifest_write(arena, proteus, directory, files, manifest, builder);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_signature_ed25519_sign(private_key, nexus_strings_string_builder_string_get(builder),
                                         nexus_strings_string_builder_length_get(builder), signature);
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  manifest_path  = nexus_filesystem_path_create_joined(directory, C_MANIFEST_FILE);
  signature_path = nexus_filesystem_path_create_joined(directory, C_SIGNATURE_FILE);
  error          = nexus_filesystem_bytes_write(&manifest_path, (const byte *)nexus_strings_string_builder_string_get(builder),
                                                nexus_strings_string_builder_length_get(builder));

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  error = nexus_filesystem_bytes_write(&signature_path, signature, NEXUS_SIZEOF(signature));

  /* The old signature is still there, so the manifest it signs goes back. */
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    restored = nexus_filesystem_bytes_write(&manifest_path, bytes, size);

    if (restored->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return NEXUS_PROGRAM_ERRORS_WRAP(restored, error->code, "the signature could not be written (%s), and the manifest could not be restored",
                                       error->message);
    }
  }

  return error;
}

NexusError *concordia_package_seal(ProteusRuntime *proteus, const NexusPath *directory,
                                   const byte private_key[NEXUS_SIGNATURE_ED25519_PRIVATE_KEY_SIZE]) {
  NexusDataArena     arena;
  NexusStringBuilder builder;
  NexusPath          resolved;
  NexusError        *error;

  NEXUS_PROGRAM_PRECONDITION(directory != NULL && private_key != NULL, "concordia_package_seal: NULL argument");

  error = nexus_filesystem_path_resolve(directory, &resolved);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  nexus_data_arena_initialize(&arena);
  builder = nexus_strings_string_builder_create_growable(0U);
  error   = c_package_seal_resolved(&arena, proteus, &resolved, private_key, &builder);

  nexus_strings_string_builder_destroy(&builder);
  nexus_data_arena_release(&arena);

  return error;
}

/* Summary: writes a new local package's manifest and empty patch file, or refuses it. */
static NexusError *c_package_local_write(NexusDataArena *arena, const NexusPath *directory, const char *identifier, NexusStringBuilder *builder) {
  CVerification   verification;
  NexusJsonWriter writer;
  NexusPath       manifest_path   = nexus_filesystem_path_create_joined(directory, C_MANIFEST_FILE);
  NexusPath       patch_directory = nexus_filesystem_path_create_joined(directory, C_LOCAL_PATCH_DIRECTORY);
  NexusPath       patch_path      = nexus_filesystem_path_create_joined(directory, C_LOCAL_PATCH_FILE);
  NexusError     *error;
  boolean         is_present = FALSE;

  writer = nexus_json_writer_create(builder);
  nexus_json_writer_object_begin(&writer);
  nexus_json_writer_key(&writer, C_MEMBER_FORMAT);
  nexus_json_writer_uint32(&writer, C_FORMAT_NUMBER);
  nexus_json_writer_key(&writer, C_MEMBER_ID);
  nexus_json_writer_string(&writer, identifier);
  nexus_json_writer_key(&writer, C_MEMBER_NAME);
  nexus_json_writer_string(&writer, identifier);
  nexus_json_writer_key(&writer, C_MEMBER_VERSION);
  nexus_json_writer_string(&writer, C_LOCAL_VERSION);
  nexus_json_writer_key(&writer, C_MEMBER_PATCHES);
  nexus_json_writer_array_begin(&writer);
  nexus_json_writer_string(&writer, C_LOCAL_PATCH_FILE);
  nexus_json_writer_array_end(&writer);
  nexus_json_writer_object_end(&writer);
  error = nexus_json_writer_finish(&writer);

  /* An identifier that is not UTF-8 is one no manifest may hold. */
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return NEXUS_PROGRAM_ERRORS_WRAP(error, GLOBAL_CONCORDIA_LIBRARY_REFUSED_MANIFEST, "'%s': %s", directory->buffer,
                                     "concordia.json is not valid JSON");
  }

  /* Only the identifier can be at fault, and reading the manifest back says how. */
  nexus_memory_bytes_clear(&verification, NEXUS_SIZEOF(verification));

  if (c_package_manifest_parse(arena, nexus_strings_string_builder_string_get(builder), nexus_strings_string_builder_length_get(builder),
                               &verification) == NULL) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_CONCORDIA_LIBRARY_REFUSED_MANIFEST, "'%s': %s", directory->buffer, verification.detail);
  }

  error = nexus_filesystem_path_exists(&manifest_path, &is_present, FALSE);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && is_present) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_CONCORDIA_LIBRARY_REFUSED_MANIFEST, "'%s': %s", directory->buffer, "there is a concordia.json already");
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_filesystem_directory_create_parents(&patch_directory);
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_filesystem_path_exists(&patch_path, &is_present, FALSE);
  }

  /* A patch file that is there holds someone's adjustments. */
  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && !is_present) {
    error = nexus_filesystem_text_write(&patch_path, C_LOCAL_PATCH_EMPTY, nexus_strings_string_length_get(C_LOCAL_PATCH_EMPTY));
  }

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_filesystem_text_write(&manifest_path, nexus_strings_string_builder_string_get(builder),
                                        nexus_strings_string_builder_length_get(builder));
  }

  return error;
}

NexusError *concordia_package_local_create(const NexusPath *directory, const char *identifier) {
  NexusDataArena     arena;
  NexusStringBuilder builder;
  NexusError        *error;

  NEXUS_PROGRAM_PRECONDITION(directory != NULL && identifier != NULL, "concordia_package_local_create: NULL argument");

  nexus_data_arena_initialize(&arena);
  builder = nexus_strings_string_builder_create_growable(0U);
  error   = c_package_local_write(&arena, directory, identifier, &builder);

  nexus_strings_string_builder_destroy(&builder);
  nexus_data_arena_release(&arena);

  return error;
}
