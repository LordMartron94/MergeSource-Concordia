#include <nexus.h>

#include "../concordia.h"

/*
Fixes a set of enabled packages with one proposal: prints what the proposal
changes, accepts it and prints the order in which the packages then load. Where
nothing can be proposed, prints why. One trusted signer signed them all.

  c_propose_packages <packages directory> <public key> <identifier or namespace>
                     <enabled identifier> ...
*/

#define C_PROPOSE_ARGUMENT_DIRECTORY     1
#define C_PROPOSE_ARGUMENT_KEY           2
#define C_PROPOSE_ARGUMENT_IDENTIFIERS   3
#define C_PROPOSE_ARGUMENT_FIRST_ENABLED 4

/* In the order of ConcordiaChangeKind. */
static const char *const c_propose_changes[] = {"enable", "disable", "version", "provider", "override"};

static void c_propose_check(NexusError *error) {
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

  ConcordiaCatalog        *catalog;
  const ConcordiaProposal *proposal;
  const ConcordiaPlan     *plan;
  const ConcordiaPackage  *package;

  uint32  i;
  int     argument;
  boolean is_fixed;

  if (argc <= C_PROPOSE_ARGUMENT_FIRST_ENABLED ||
      !nexus_hash_digest_parse(argv[C_PROPOSE_ARGUMENT_KEY], signer.public_key, NEXUS_SIZEOF(signer.public_key)) ||
      argv[C_PROPOSE_ARGUMENT_IDENTIFIERS][0] == '\0') {
    c_propose_check(
        nexus_stdio_stderr_write_cstring("Usage: c_propose_packages <packages directory> <public key> <identifier or namespace> <enabled> ...\n"));

    return 1;
  }

  signer.identifiers   = argv[C_PROPOSE_ARGUMENT_IDENTIFIERS];
  trust.signers        = &signer;
  trust.signer_count   = 1U;
  trust.allow_unsigned = FALSE;
  directory            = nexus_filesystem_path_create(argv[C_PROPOSE_ARGUMENT_DIRECTORY]);

  nexus_data_arena_initialize(&arena);
  catalog = concordia_catalog_create(&arena);
  c_propose_check(concordia_catalog_directory_add(catalog, &directory, &trust));

  nexus_memory_bytes_clear(&profile, NEXUS_SIZEOF(profile));

  for (argument = C_PROPOSE_ARGUMENT_FIRST_ENABLED; argument < argc; argument++) {
    concordia_profile_enable(&arena, &profile, argv[argument], NULL);
  }

  proposal = concordia_proposal_compute(&arena, catalog, &profile, NULL);

  for (i = 0U; i < proposal->change_count; i++) {
    const ConcordiaChange *change = &proposal->changes[i];

    c_propose_check(nexus_stdio_stdout_write_formatted("%s %s", c_propose_changes[change->kind], change->subject));

    if (change->from != NULL) {
      c_propose_check(nexus_stdio_stdout_write_formatted(" from %s", change->from));
    }

    if (change->to != NULL) {
      c_propose_check(nexus_stdio_stdout_write_formatted(" to %s", change->to));
    }

    c_propose_check(nexus_stdio_stdout_write_formatted("\n"));
  }

  is_fixed = proposal->status == CPS_UNCHANGED || proposal->status == CPS_PROPOSED;

  if (proposal->status == CPS_PROPOSED) {
    profile = proposal->profile;
  }

  if (is_fixed) {
    plan = concordia_plan_compute(&arena, catalog, &profile);

    for (i = 0U; i < plan->count; i++) {
      package = concordia_catalog_package_get(catalog, plan->order[i]);
      c_propose_check(nexus_stdio_stdout_write_formatted("%s %s\n", package->identifier, nexus_json_member_text_get(package->manifest, "version")));
    }
  }

  for (i = 0U; i < proposal->issues.count; i++) {
    c_propose_check(nexus_stdio_stdout_write_formatted("%s\n", concordia_issue_format(&arena, &proposal->issues.items[i])));
  }

  c_propose_check(nexus_stdio_stdout_flush());
  nexus_data_arena_release(&arena);

  return is_fixed ? 0 : 1;
}
