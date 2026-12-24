#include <nexus.h>

#include "../concordia.h"

/*
Lists the packages in a directory that one trusted signer signed, then why each
other one was left out.

  c_list_packages <packages directory> <public key> <identifier or namespace>
*/

static void c_list_check(NexusError *error) {
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    NEXUS_PROGRAM_PANIC_ERROR(error);
  }
}

int main(int argc, char **argv) {
  NexusDataArena          arena;
  ConcordiaSigner         signer;
  ConcordiaTrust          trust;
  ConcordiaCatalog       *catalog;
  ConcordiaIssues         issues;
  const ConcordiaPackage *package;
  NexusPath               directory;
  uint32                  i;

  if (argc != 4 || !nexus_hash_digest_parse(argv[2], signer.public_key, NEXUS_SIZEOF(signer.public_key)) || argv[3][0] == '\0') {
    c_list_check(nexus_stdio_stderr_write_cstring("Usage: c_list_packages <packages directory> <public key> <identifier or namespace>\n"));

    return 1;
  }

  signer.identifiers   = argv[3];
  trust.signers        = &signer;
  trust.signer_count   = 1U;
  trust.allow_unsigned = FALSE;
  directory            = nexus_filesystem_path_create(argv[1]);

  nexus_data_arena_initialize(&arena);
  catalog = concordia_catalog_create(&arena);
  c_list_check(concordia_catalog_directory_add(catalog, &directory, &trust));

  for (i = 0U; i < concordia_catalog_package_count(catalog); i++) {
    package = concordia_catalog_package_get(catalog, i);
    c_list_check(nexus_stdio_stdout_write_formatted("%s %s\n", package->identifier, nexus_json_member_text_get(package->manifest, "version")));
  }

  issues = concordia_catalog_issues_get(catalog);

  for (i = 0U; i < issues.count; i++) {
    c_list_check(nexus_stdio_stdout_write_formatted("%s\n", concordia_issue_format(&arena, &issues.items[i])));
  }

  c_list_check(nexus_stdio_stdout_flush());
  nexus_data_arena_release(&arena);

  return 0;
}
