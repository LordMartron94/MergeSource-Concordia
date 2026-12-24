#include <nexus.h>

#include "../concordia.h"
#include "./c_internal.h"

NexusError *c_package_verify(NexusDataArena *arena, const NexusPath *directory, const ConcordiaTrust *trust, CVerification *out_verification) {
  NexusError      *error;
  NexusPath        manifest_path;
  const NexusJson *manifest;
  CPackage        *package;
  byte            *bytes = NULL;
  uint_large       size  = 0U;

  (void)trust;

  manifest_path = *directory;
  nexus_filesystem_path_join(&manifest_path, C_MANIFEST_FILE);
  error = nexus_filesystem_bytes_read_allocated(&manifest_path, &bytes, &size);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  error = nexus_json_parse(arena, (const char *)bytes, size, &manifest);
  nexus_memory_deallocate(bytes);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  package                     = (CPackage *)nexus_data_arena_allocate(arena, NEXUS_SIZEOF(*package));
  package->package.identifier = nexus_json_member_text_get(manifest, "id");
  package->package.name       = nexus_json_member_text_get(manifest, "name");
  package->package.manifest   = manifest;
  (void)c_version_parse(nexus_json_member_text_get(manifest, "version"), &package->package.version);

  out_verification->package = package;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}
