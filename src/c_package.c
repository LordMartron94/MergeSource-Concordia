#include <nexus.h>
#include <proteus.h>

#include "../concordia.h"
#include "./c_internal.h"

#define C_FAULT_NOT_LISTED  "\" is not listed in \"files\""
#define C_FAULT_DIFFERS     "\" differs from its hash"
#define C_FAULT_MISSING     "\" is missing"
#define C_FAULT_LINK        "\" is a link"
#define C_FAULT_NOT_FILE    "\" is not a regular file"
#define C_FAULT_NO_MANIFEST "there is no concordia.json"
#define C_FAULT_NOT_JSON    "concordia.json is not valid JSON ("
#define C_FAULT_RUNTIME     "a package with a binary needs a Proteus runtime to be sealed"
#define C_SEAL_REFUSAL      "'%s': %s"
#define C_SEAL_NOT_FILE     "'%s': \"%s\" is a link or not a regular file"
#define C_FAULT_LOCAL_CODE  "a local package holds data only, and this one names a binary"
#define C_FAULT_PRESENT     "there is a concordia.json already"
#define C_CLOSE_PARENTHESIS ")"
#define C_QUOTE             "\""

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
    out_verification->detail = c_text_join(arena, C_FAULT_NOT_JSON, error->message, C_CLOSE_PARENTHESIS);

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
  (void)c_version_parse(nexus_json_member_text_get(manifest, C_MEMBER_VERSION), &package->package.version);

  return package;
}

/* A file the manifest lists. The path comes first, for c_path_compare. */
typedef struct CListed {
  const char *path;
  byte        digest[NEXUS_HASH_SHA256_SIZE];
} CListed;

/* Summary: TRUE for a file that a manifest lists: not the manifest or its signature. */
static boolean c_package_file_is_content(const CFile *file) {
  return file->type == NPT_FILE && !nexus_strings_string_equals(file->path, C_MANIFEST_FILE) &&
         !nexus_strings_string_equals(file->path, C_SIGNATURE_FILE);
}

/* Summary: keeps the patch files of a local package as they are now. */
static NexusError *c_package_local_patches_read(NexusDataArena *arena, const NexusPath *directory, CPackage *package) {
  NexusError *error;
  byte       *bytes;
  uint32      i;

  for (i = 0U; i < package->patch_count; i++) {
    error = c_files_read(arena, directory, package->patches[i].path, &bytes, &package->patches[i].size);

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }

    bytes[package->patches[i].size] = '\0';
    package->patches[i].text        = (const char *)bytes;
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/*
Summary: what a local package's manifest names that it may not or does not
  hold, or NULL. Its "files" are not read.
*/
static const char *c_package_local_check(NexusDataArena *arena, const NexusJson *manifest, const CFiles *files) {
  const char **present;
  uint32       present_count = 0U;
  uint32       i;

  if (nexus_json_member_get(manifest, C_MEMBER_BINARY) != NULL) {
    return C_FAULT_LOCAL_CODE;
  }

  present = (const char **)nexus_data_arena_allocate(arena, (uint_large)files->count * NEXUS_SIZEOF(*present));

  for (i = 0U; i < files->count; i++) {
    if (c_package_file_is_content(&files->items[i])) {
      present[present_count] = files->items[i].path;
      present_count++;
    }
  }

  return c_manifest_references_check(arena, manifest, present, present_count);
}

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
    nexus_data_array_sort(&view, c_path_compare, NULL);
  }

  for (i = 0U; i < files->count; i++) {
    if (!c_package_file_is_content(&files->items[i])) {
      continue;
    }

    order = next < listed_count ? c_path_compare(&files->items[i], &listed[next], NULL) : -1;

    if (order < 0) {
      *out_fault = c_text_join(arena, C_QUOTE, files->items[i].path, C_FAULT_NOT_LISTED);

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

    if (!nexus_memory_bytes_equal(digest, listed[next].digest, NEXUS_SIZEOF(digest))) {
      *out_fault = c_text_join(arena, C_QUOTE, listed[next].path, C_FAULT_DIFFERS);

      return NEXUS_PROGRAM_ERROR_SUCCESS();
    }

    next++;
  }

  if (next < listed_count) {
    *out_fault = c_text_join(arena, C_QUOTE, listed[next].path, C_FAULT_MISSING);
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

NexusError *c_package_verify(NexusDataArena *arena, const NexusPath *directory, const ConcordiaTrust *trust, CVerification *out_verification) {
  NexusError *error;
  NexusPath   resolved;
  CFiles      files;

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
    error = c_files_collect(arena, &resolved, TRUE, &files);
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  for (i = 0U; i < files.count; i++) {
    if (files.items[i].type == NPT_SYMLINK) {
      out_verification->detail = c_text_join(arena, C_QUOTE, files.items[i].path, C_FAULT_LINK);

      return NEXUS_PROGRAM_ERROR_SUCCESS();
    }

    if (files.items[i].type != NPT_FILE && files.items[i].type != NPT_DIRECTORY) {
      out_verification->detail = c_text_join(arena, C_QUOTE, files.items[i].path, C_FAULT_NOT_FILE);

      return NEXUS_PROGRAM_ERROR_SUCCESS();
    }

    has_manifest  = has_manifest || (files.items[i].type == NPT_FILE && nexus_strings_string_equals(files.items[i].path, C_MANIFEST_FILE));
    has_signature = has_signature || (files.items[i].type == NPT_FILE && nexus_strings_string_equals(files.items[i].path, C_SIGNATURE_FILE));
  }

  if (!has_manifest) {
    out_verification->detail = C_FAULT_NO_MANIFEST;

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  error = c_files_read(arena, &resolved, C_MANIFEST_FILE, &bytes, &size);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  manifest = c_package_manifest_parse(arena, (const char *)bytes, size, out_verification);

  if (manifest == NULL) {
    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  listed = nexus_json_member_get(manifest, C_MEMBER_FILES);

  if (trust == NULL) {
    fault = c_package_local_check(arena, manifest, &files);
  } else {
    fault = c_manifest_references_check(arena, manifest, listed == NULL ? NULL : listed->keys, listed == NULL ? 0U : listed->count);
  }

  if (fault != NULL) {
    out_verification->detail = fault;

    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  if (trust != NULL && has_signature) {
    error = c_files_read(arena, &resolved, C_SIGNATURE_FILE, &signature, &signature_size);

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
    error = c_package_files_verify(arena, &resolved, &files, listed, package, &fault);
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
    fault = c_text_join(arena, C_QUOTE, listed->keys[0], C_FAULT_MISSING);
  }

  if (fault != NULL) {
    out_verification->detail = fault;

    return;
  }

  package = c_package_create(arena, manifest);

  if (patches_json != NULL) {
    package->patches         = (CPatch *)nexus_data_arena_allocate(arena, NEXUS_SIZEOF(*package->patches));
    package->patch_count     = 1U;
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
      error = NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_NEXUS_JSON_ERROR_REFUSED, C_SEAL_REFUSAL, directory->buffer, fault);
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
static NexusError *c_package_manifest_write(NexusDataArena *arena, ProteusRuntime *proteus, const NexusPath *directory, const CFiles *files,
                                            const NexusJson *manifest, NexusStringBuilder *builder) {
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

  listed = (const char **)nexus_data_arena_allocate(arena, (uint_large)files->count * NEXUS_SIZEOF(*listed));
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

  for (i = 0U; i < files->count; i++) {
    if (!c_package_file_is_content(&files->items[i])) {
      continue;
    }

    nexus_data_arena_initialize(&scratch);
    error = c_files_read(&scratch, directory, files->items[i].path, &bytes, &size);

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      error = nexus_hash_sha256(bytes, size, digest);
    }

    nexus_data_arena_release(&scratch);

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }

    nexus_hash_digest_format(digest, NEXUS_SIZEOF(digest), hex, NEXUS_SIZEOF(hex));
    nexus_json_writer_key(&writer, files->items[i].path);
    nexus_json_writer_string(&writer, hex);
    listed[listed_count] = files->items[i].path;
    listed_count++;
  }

  nexus_json_writer_object_end(&writer);
  fault = c_manifest_references_check(arena, manifest, listed, listed_count);

  if (fault != NULL) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_NEXUS_JSON_ERROR_REFUSED, C_SEAL_REFUSAL, directory->buffer, fault);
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
  CFiles           files;
  const NexusJson *manifest;
  const char      *fault;

  byte       signature[NEXUS_SIGNATURE_ED25519_SIZE];
  byte      *bytes;
  uint_large size;
  uint32     i;

  error = c_files_collect(arena, directory, TRUE, &files);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  for (i = 0U; i < files.count; i++) {
    if (files.items[i].type != NPT_FILE && files.items[i].type != NPT_DIRECTORY) {
      return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_NEXUS_FILESYSTEM_ERROR_NOT_REGULAR_FILE, C_SEAL_NOT_FILE, directory->buffer, files.items[i].path);
    }
  }

  error = c_files_read(arena, directory, C_MANIFEST_FILE, &bytes, &size);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_json_parse(arena, (const char *)bytes, size, &manifest);
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  fault = c_manifest_check(arena, manifest);

  if (fault == NULL && proteus == NULL && nexus_json_member_get(manifest, C_MEMBER_BINARY) != NULL) {
    fault = C_FAULT_RUNTIME;
  }

  if (fault != NULL) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_NEXUS_JSON_ERROR_REFUSED, C_SEAL_REFUSAL, directory->buffer, fault);
  }

  error = c_package_manifest_write(arena, proteus, directory, &files, manifest, builder);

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

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_filesystem_bytes_write(&signature_path, signature, NEXUS_SIZEOF(signature));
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

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  /* Only the identifier can be at fault, and reading the manifest back says how. */
  nexus_memory_bytes_clear(&verification, NEXUS_SIZEOF(verification));

  if (c_package_manifest_parse(arena, nexus_strings_string_builder_string_get(builder), nexus_strings_string_builder_length_get(builder),
                               &verification) == NULL) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_NEXUS_JSON_ERROR_REFUSED, C_SEAL_REFUSAL, directory->buffer, verification.detail);
  }

  nexus_filesystem_path_join(&manifest_path, C_MANIFEST_FILE);
  nexus_filesystem_path_join(&patch_directory, C_LOCAL_PATCH_DIRECTORY);
  nexus_filesystem_path_join(&patch_path, C_LOCAL_PATCH_FILE);
  error = nexus_filesystem_path_exists(&manifest_path, &is_present, FALSE);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && is_present) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_NEXUS_JSON_ERROR_REFUSED, C_SEAL_REFUSAL, directory->buffer, C_FAULT_PRESENT);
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
