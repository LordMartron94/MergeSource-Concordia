#include <nexus.h>

#include "../concordia.h"

/*
Prints the order in which the enabled packages of a directory load, then why
each other package was left out. One trusted signer signed them all.

  c_plan_packages <packages directory> <public key> <identifier or namespace>
                  <enabled identifier> ...
*/

#define C_PLAN_ARGUMENT_DIRECTORY     1
#define C_PLAN_ARGUMENT_KEY           2
#define C_PLAN_ARGUMENT_IDENTIFIERS   3
#define C_PLAN_ARGUMENT_FIRST_ENABLED 4

static void c_plan_check(NexusError *error) {
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    NEXUS_PROGRAM_PANIC_ERROR(error);
  }
}

int main(int argc, char **argv) {
  NexusDataArena   arena;
  ConcordiaSigner  signer;
  ConcordiaTrust   trust;
  ConcordiaProfile profile;
  NexusPath        directory;

  ConcordiaCatalog       *catalog;
  const ConcordiaPlan    *plan;
  const ConcordiaPackage *package;

  uint32 i;
  int    argument;

  if (argc <= C_PLAN_ARGUMENT_FIRST_ENABLED ||
      !nexus_hash_digest_parse(argv[C_PLAN_ARGUMENT_KEY], signer.public_key, NEXUS_SIZEOF(signer.public_key)) ||
      argv[C_PLAN_ARGUMENT_IDENTIFIERS][0] == '\0') {
    c_plan_check(
        nexus_stdio_stderr_write_cstring("Usage: c_plan_packages <packages directory> <public key> <identifier or namespace> <enabled> ...\n"));

    return 1;
  }

  signer.identifiers   = argv[C_PLAN_ARGUMENT_IDENTIFIERS];
  trust.signers        = &signer;
  trust.signer_count   = 1U;
  trust.allow_unsigned = FALSE;
  directory            = nexus_filesystem_path_create(argv[C_PLAN_ARGUMENT_DIRECTORY]);

  nexus_data_arena_initialize(&arena);
  catalog = concordia_catalog_create(&arena);
  c_plan_check(concordia_catalog_directory_add(catalog, &directory, &trust));

  nexus_memory_bytes_clear(&profile, NEXUS_SIZEOF(profile));

  for (argument = C_PLAN_ARGUMENT_FIRST_ENABLED; argument < argc; argument++) {
    concordia_profile_enable(&arena, &profile, argv[argument], NULL);
  }

  plan = concordia_plan_compute(&arena, catalog, &profile);

  for (i = 0U; i < plan->count; i++) {
    package = concordia_catalog_package_get(catalog, plan->order[i]);
    c_plan_check(nexus_stdio_stdout_write_formatted("%s %s\n", package->identifier, nexus_json_member_text_get(package->manifest, "version")));
  }

  for (i = 0U; i < plan->issues.count; i++) {
    c_plan_check(nexus_stdio_stdout_write_formatted("%s\n", concordia_issue_format(&arena, &plan->issues.items[i])));
  }

  c_plan_check(nexus_stdio_stdout_flush());
  nexus_data_arena_release(&arena);

  return 0;
}
