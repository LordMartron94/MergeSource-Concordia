#include <nexus.h>
#include <proteus.h>

#include "../concordia.h"
#include "./c_internal.h"

#define C_FAULT_NOT_LISTED  "\"%s\" is not listed in \"files\""
#define C_FAULT_MISSING     "\"%s\" is missing"
#define C_FAULT_LINK        "\"%s\" is a link"
#define C_FAULT_NOT_FILE    "\"%s\" is not a regular file"
#define C_FAULT_NOT_JSON    "concordia.json is not valid JSON (%s)"
#define C_FAULT_UNPARSED    "concordia.json is not valid JSON"
#define C_FAULT_TOO_LONG    "a path in it is too long"
#define C_SEAL_NOT_RESTORED "the signature could not be written (%s), and the manifest could not be restored"
#define C_FAULT_NO_MANIFEST "there is no concordia.json"
#define C_FAULT_RUNTIME     "a package with a binary needs a Proteus runtime to be sealed"
#define C_SEAL_NOT_FILE     "'%s': \"%s\" is a link or not a regular file"
#define C_FAULT_LOCAL_CODE  "a local package holds data only, and this one names a binary"
#define C_FAULT_PRESENT     "there is a concordia.json already"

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
    out_verification->detail = nexus_data_arena_string_format(arena, C_FAULT_NOT_JSON, error->message);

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
  package->patches            = NULL;
  package->patch_count        = 0U;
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
  uint32      i;

  for (i = 0U; i < package->patch_count; i++) {
    error = nexus_filesystem_bytes_read_beneath(arena, directory, package->patches[i].path, &bytes, &package->patches[i].size);

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }

    package->patches[i].text = (const char *)bytes;
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/*
Summary: what a local package's manifest names that it may not or does not
  hold, or NULL. Its "files" are not read.
*/
static const char *c_package_local_check(NexusDataArena *arena, const NexusJson *manifest, const NexusFilesystemEntry *files, uint32 file_count) {
  const char **present;
  uint32       present_count = 0U;
  uint32       i;

  if (nexus_json_member_get(manifest, C_MEMBER_BINARY) != NULL) {
    return C_FAULT_LOCAL_CODE;
  }

  present = (const char **)nexus_data_arena_allocate(arena, (uint_large)file_count * NEXUS_SIZEOF(*present));

  for (i = 0U; i < file_count; i++) {
    if (c_package_file_is_content(&files[i])) {
      present[present_count] = files[i].path;
      present_count++;
    }
  }

  return c_manifest_references_check(arena, manifest, present, present_count);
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
static NexusError *c_package_files_verify(NexusDataArena *arena, const NexusPath *directory, const NexusFilesystemEntry *files, uint32 file_count,
                                          const NexusJson *listed_files, CPackage *package, const char **out_fault) {
  NexusDataArena scratch;
  NexusDataArray view;
  NexusError    *error;
  CListed       *listed;
  byte           digest[NEXUS_HASH_SHA256_SIZE];
  byte          *bytes;
  uint_large     size;

  uint32 listed_count = listed_files == NULL ? 0U : listed_files->count;
  uint32 next         = 0U;
  uint32 patch;
  uint32 i;
  int32  order;

  *out_fault = NULL;
  listed     = (CListed *)nexus_data_arena_allocate(arena, (uint_large)listed_count * NEXUS_SIZEOF(*listed));

  for (i = 0U; i < listed_count; i++) {
    listed[i].path = listed_files->keys[i];

    if (!nexus_hash_digest_parse(listed_files->items[i]->text, listed[i].digest, NEXUS_SIZEOF(listed[i].digest))) {
      NEXUS_PROGRAM_PANIC("\"%s\" passed the manifest check without a digest", listed[i].path);
    }
  }

  if (listed_count > 1U) {
    view = nexus_data_array_view_create(listed, NEXUS_SIZEOF(listed[0]), listed_count);
    nexus_data_array_sort(&view, nexus_strings_string_pointer_compare, NULL);
  }

  for (i = 0U; i < file_count; i++) {
    if (!c_package_file_is_content(&files[i])) {
      continue;
    }

    order = next < listed_count ? nexus_strings_string_compare(files[i].path, listed[next].path) : -1;

    if (order < 0) {
      *out_fault = nexus_data_arena_string_format(arena, C_FAULT_NOT_LISTED, files[i].path);

      return NEXUS_PROGRAM_ERROR_SUCCESS();
    }

    if (order > 0) {
      break;
    }

    nexus_data_arena_initialize(&scratch);
    error = c_package_file_read(&scratch, directory, listed[next].path, &bytes, &size, digest);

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

    if (!nexus_memory_bytes_equal(digest, listed[next].digest, NEXUS_SIZEOF(digest))) {
      *out_fault = nexus_data_arena_string_format(arena, C_FAULT_DIFFERS, listed[next].path);

      return NEXUS_PROGRAM_ERROR_SUCCESS();
    }

    next++;
  }

  if (next < listed_count) {
    *out_fault = nexus_data_arena_string_format(arena, C_FAULT_MISSING, listed[next].path);
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *c_package_verify(NexusDataArena *arena, const NexusPath *directory, const ConcordiaTrust *trust, CVerification *out_verification) {
  NexusError *error;
  NexusPath   resolved;

  NexusFilesystemEntry *files      = NULL;
  uint32                file_count = 0U;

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
  uint32     i;

  nexus_memory_bytes_clear(out_verification, NEXUS_SIZEOF(*out_verification));
  out_verification->kind = CIK_REJECTED_MANIFEST;

  error = nexus_filesystem_path_resolve(directory, &resolved);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_filesystem_directory_entries_collect(arena, &resolved, TRUE, &files, &file_count);
  }

  /* A tree too deep to name is the package's fault, and not one that stops the caller. */
  if (error->code == GLOBAL_NEXUS_FILESYSTEM_ERROR_PATH_TOO_LONG) {
    out_verification->detail = C_FAULT_TOO_LONG;

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  for (i = 0U; i < file_count; i++) {
    if (files[i].type == NPT_SYMLINK) {
      out_verification->detail = nexus_data_arena_string_format(arena, C_FAULT_LINK, files[i].path);

      return NEXUS_PROGRAM_ERROR_SUCCESS();
    }

    if (files[i].type != NPT_FILE && files[i].type != NPT_DIRECTORY) {
      out_verification->detail = nexus_data_arena_string_format(arena, C_FAULT_NOT_FILE, files[i].path);

      return NEXUS_PROGRAM_ERROR_SUCCESS();
    }

    has_manifest  = has_manifest || (files[i].type == NPT_FILE && nexus_strings_string_equals(files[i].path, C_MANIFEST_FILE));
    has_signature = has_signature || (files[i].type == NPT_FILE && nexus_strings_string_equals(files[i].path, C_SIGNATURE_FILE));
  }

  if (!has_manifest) {
    out_verification->detail = C_FAULT_NO_MANIFEST;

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
    fault = c_package_local_check(arena, manifest, files, file_count);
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

  patches              = nexus_json_member_get(manifest, C_MEMBER_PATCHES);
  package->patch_count = patches == NULL ? 0U : patches->count;
  package->patches     = (CPatch *)nexus_data_arena_allocate(arena, (uint_large)package->patch_count * NEXUS_SIZEOF(*package->patches));

  for (i = 0U; i < package->patch_count; i++) {
    package->patches[i].path = patches->items[i]->text;
  }

  if (trust == NULL) {
    error = c_package_local_patches_read(arena, &resolved, package);
    fault = NULL;
  } else {
    error = c_package_files_verify(arena, &resolved, files, file_count, listed, package, &fault);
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
    fault = nexus_data_arena_string_format(arena, C_FAULT_MISSING, listed->keys[0]);
  }

  if (fault != NULL) {
    out_verification->detail = fault;

    return;
  }

  package = c_package_create(arena, manifest);

  if (patches_json != NULL) {
    package->patches         = (CPatch *)nexus_data_arena_allocate(arena, NEXUS_SIZEOF(*package->patches));
    package->patch_count     = 1U;
    package->patches[0].path = NULL;
    package->patches[0].size = nexus_strings_string_length_get(patches_json);
    package->patches[0].text = nexus_data_arena_text_copy(arena, patches_json, package->patches[0].size);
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
      error = NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_CONCORDIA_LIBRARY_REFUSED_MANIFEST, C_REFUSAL, directory->buffer, fault);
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
static NexusError *c_package_manifest_write(NexusDataArena *arena, ProteusRuntime *proteus, const NexusPath *directory,
                                            const NexusFilesystemEntry *files, uint32 file_count, const NexusJson *manifest,
                                            NexusStringBuilder *builder) {
  NexusJsonWriter writer;
  NexusDataArena  scratch;
  NexusError     *error;
  byte            digest[NEXUS_HASH_SHA256_SIZE];
  char            hex[NEXUS_HASH_HEX_BUFFER_SIZE(NEXUS_HASH_SHA256_SIZE)];
  const char    **listed;
  const char     *fault;
  byte           *bytes;
  uint_large      size;
  uint32          listed_count = 0U;
  uint32          i;

  listed = (const char **)nexus_data_arena_allocate(arena, (uint_large)file_count * NEXUS_SIZEOF(*listed));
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

  for (i = 0U; i < file_count; i++) {
    if (!c_package_file_is_content(&files[i])) {
      continue;
    }

    nexus_data_arena_initialize(&scratch);
    error = c_package_file_read(&scratch, directory, files[i].path, &bytes, &size, digest);

    nexus_data_arena_release(&scratch);

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }

    nexus_hash_digest_format(digest, NEXUS_SIZEOF(digest), hex, NEXUS_SIZEOF(hex));
    nexus_json_writer_key(&writer, files[i].path);
    nexus_json_writer_string(&writer, hex);
    listed[listed_count] = files[i].path;
    listed_count++;
  }

  nexus_json_writer_object_end(&writer);
  fault = c_manifest_references_check(arena, manifest, listed, listed_count);

  if (fault != NULL) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_CONCORDIA_LIBRARY_REFUSED_MANIFEST, C_REFUSAL, directory->buffer, fault);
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

  NexusFilesystemEntry *files      = NULL;
  uint32                file_count = 0U;
  NexusError           *restored;

  byte       signature[NEXUS_SIGNATURE_ED25519_SIZE];
  byte      *bytes;
  uint_large size;
  uint32     i;

  error = nexus_filesystem_directory_entries_collect(arena, directory, TRUE, &files, &file_count);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  for (i = 0U; i < file_count; i++) {
    if (files[i].type != NPT_FILE && files[i].type != NPT_DIRECTORY) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_CONCORDIA_LIBRARY_UNSEALABLE_FILE, C_SEAL_NOT_FILE, directory->buffer, files[i].path);
    }
  }

  error = nexus_filesystem_bytes_read_beneath(arena, directory, C_MANIFEST_FILE, &bytes, &size);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  error = nexus_json_parse(arena, (const char *)bytes, size, &manifest);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return NEXUS_PROGRAM_ERRORS_WRAP(error, GLOBAL_CONCORDIA_LIBRARY_REFUSED_MANIFEST, C_REFUSAL, directory->buffer, C_FAULT_UNPARSED);
  }

  fault = c_manifest_check(arena, manifest);

  if (fault == NULL && proteus == NULL && nexus_json_member_get(manifest, C_MEMBER_BINARY) != NULL) {
    fault = C_FAULT_RUNTIME;
  }

  if (fault != NULL) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_CONCORDIA_LIBRARY_REFUSED_MANIFEST, C_REFUSAL, directory->buffer, fault);
  }

  error = c_package_manifest_write(arena, proteus, directory, files, file_count, manifest, builder);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_signature_ed25519_sign(private_key, nexus_strings_string_builder_string_get(builder),
                                         nexus_strings_string_builder_length_get(builder), signature);
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  manifest_path  = *directory;
  signature_path = *directory;
  nexus_filesystem_path_join(&manifest_path, C_MANIFEST_FILE);
  nexus_filesystem_path_join(&signature_path, C_SIGNATURE_FILE);
  error = nexus_filesystem_bytes_write(&manifest_path, (const byte *)nexus_strings_string_builder_string_get(builder),
                                       nexus_strings_string_builder_length_get(builder));

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  error = nexus_filesystem_bytes_write(&signature_path, signature, NEXUS_SIZEOF(signature));

  /* The old signature is still there, so the manifest it signs goes back. */
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    restored = nexus_filesystem_bytes_write(&manifest_path, bytes, size);

    if (restored->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return NEXUS_PROGRAM_ERRORS_WRAP(restored, error->code, C_SEAL_NOT_RESTORED, error->message);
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
  NexusPath       manifest_path   = *directory;
  NexusPath       patch_directory = *directory;
  NexusPath       patch_path      = *directory;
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
    return NEXUS_PROGRAM_ERRORS_WRAP(error, GLOBAL_CONCORDIA_LIBRARY_REFUSED_MANIFEST, C_REFUSAL, directory->buffer, C_FAULT_UNPARSED);
  }

  /* Only the identifier can be at fault, and reading the manifest back says how. */
  nexus_memory_bytes_clear(&verification, NEXUS_SIZEOF(verification));

  if (c_package_manifest_parse(arena, nexus_strings_string_builder_string_get(builder), nexus_strings_string_builder_length_get(builder),
                               &verification) == NULL) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_CONCORDIA_LIBRARY_REFUSED_MANIFEST, C_REFUSAL, directory->buffer, verification.detail);
  }

  nexus_filesystem_path_join(&manifest_path, C_MANIFEST_FILE);
  nexus_filesystem_path_join(&patch_directory, C_LOCAL_PATCH_DIRECTORY);
  nexus_filesystem_path_join(&patch_path, C_LOCAL_PATCH_FILE);
  error = nexus_filesystem_path_exists(&manifest_path, &is_present, FALSE);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && is_present) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_CONCORDIA_LIBRARY_REFUSED_MANIFEST, C_REFUSAL, directory->buffer, C_FAULT_PRESENT);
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
