/*
A game that loads packages with Concordia: it seals them, verifies them into a
catalog, takes a proposal for a profile that does not hold, starts the plugins,
reads the patched data, records the user's own tweak and overrides a clash. Read
main from top to bottom; the functions above it only keep it short. Its plugins
are c_magic_plugin.c, which owns a hook point, and c_fire_plugin.c, which hooks
it.

Run it in an empty directory, with the two plugins built from c_magic_plugin.c
and c_fire_plugin.c:

  c_application /path/to/magic.so /path/to/fire.so

It writes packages/, local/ and profile.json there and exits non-zero when
something does not happen as described.
*/
#include <nexus.h>
#include <echo.h>
#include <proteus.h>
#include <proteus_plugin_api.h>

#include "../concordia.h"

#include "c_application.h"

#define SWORD   "base.iron-sword"
#define JOURNAL "starting.txt"

static void c_application_check(boolean condition, const char *what) {
  if (!condition) {
    NEXUS_PROGRAM_CHECK(nexus_stdio_stderr_write_formatted("FAILED: %s\n", what));
    NEXUS_PROGRAM_CHECK(nexus_stdio_stdout_flush());
    NEXUS_PROGRAM_PANIC("the example did not go as described");
  }
}

static void c_application_say(const char *line) {
  NEXUS_PROGRAM_CHECK(nexus_stdio_stdout_write_formatted("%s\n", line));
}

static void c_application_issues_print(NexusDataArena *arena, ConcordiaIssues issues) {
  uint32 index;

  for (index = 0U; index < issues.count; index += 1U) {
    NEXUS_PROGRAM_CHECK(nexus_stdio_stdout_write_formatted("  issue: %s\n", concordia_issue_format(arena, &issues.items[index])));
  }
}

static void c_application_plan_print(const ConcordiaCatalog *catalog, const ConcordiaPlan *plan) {
  uint32 index;

  for (index = 0U; index < plan->count; index += 1U) {
    const ConcordiaPackage *package = concordia_catalog_package_get(catalog, plan->order[index]);

    NEXUS_PROGRAM_CHECK(nexus_stdio_stdout_write_formatted("  load %u: %s\n", index + 1U, package->identifier));
  }
}

static void c_application_file_write(const char *path, const char *text) {
  NexusPath        file    = nexus_filesystem_path_create(path);
  NexusFileHandle *handle  = NULL;
  uint_large       written = 0U;

  NEXUS_PROGRAM_CHECK(nexus_filesystem_file_ensure_parent_directory(&file));
  NEXUS_PROGRAM_CHECK(nexus_filesystem_file_open(&file, NFM_WRITE_BINARY, &handle));
  NEXUS_PROGRAM_CHECK(nexus_filesystem_file_write(handle, (const byte *)text, nexus_strings_string_length_get(text), &written));
  NEXUS_PROGRAM_CHECK(nexus_filesystem_file_close(handle));
}

/* Sealing lists every file's hash in the manifest and signs it. A package author does this once per release. */
static void c_application_seal(ProteusRuntime *proteus, const char *directory, const byte *private_key) {
  NexusPath path = nexus_filesystem_path_create(directory);

  NEXUS_PROGRAM_CHECK(concordia_package_seal(proteus, &path, private_key));
}

static void c_application_packages_write(ProteusRuntime *proteus, const byte *private_key, const char *magic_binary, const char *fire_binary) {
  NexusPath source;
  NexusPath target;

  /* The game's own data: no code. */
  c_application_file_write("packages/base/concordia.json",
                           "{\"concordia\": 1, \"id\": \"com.example.base\", \"name\": \"Base\", \"version\": \"1.0.0\","
                           " \"patches\": [\"weapons.json\"]}");
  c_application_file_write("packages/base/weapons.json", "[{\"op\": \"add-record\", \"type\": \"weapon\", \"record\": \"" SWORD "\","
                                                         " \"value\": {\"damage\": 10}}]");

  /* A plugin that owns a hook point. */
  c_application_file_write("packages/magic/concordia.json",
                           "{\"concordia\": 1, \"id\": \"" EXAMPLE_MAGIC "\", \"name\": \"Magic\", \"version\": \"1.0.0\","
                           " \"binary\": \"magic.so\", \"requires\": [{\"id\": \"com.example.base\"}],"
                           " \"declares\": [\"" EXAMPLE_DAMAGE_POINT "\"], \"patches\": [\"enchant.json\"]}");
  c_application_file_write("packages/magic/enchant.json",
                           "[{\"op\": \"add\", \"type\": \"weapon\", \"record\": \"" SWORD "\", \"field\": \"damage\", \"value\": 2}]");

  /* A plugin that hooks it. */
  c_application_file_write("packages/fire/concordia.json",
                           "{\"concordia\": 1, \"id\": \"com.example.fire\", \"name\": \"Fire\", \"version\": \"1.0.0\","
                           " \"binary\": \"fire.so\", \"requires\": [{\"id\": \"" EXAMPLE_MAGIC "\"}],"
                           " \"hooks\": [{\"point\": \"" EXAMPLE_DAMAGE_POINT "\"}], \"patches\": [\"burn.json\"]}");
  c_application_file_write("packages/fire/burn.json",
                           "[{\"op\": \"multiply\", \"type\": \"weapon\", \"record\": \"" SWORD "\", \"field\": \"damage\", \"value\": 2}]");

  /* A content package that says it cannot be used with fire. */
  c_application_file_write("packages/peace/concordia.json",
                           "{\"concordia\": 1, \"id\": \"com.example.peace\", \"name\": \"Peace\", \"version\": \"1.0.0\","
                           " \"incompatibilities\": [{\"id\": \"com.example.peace.no-fire\", \"version\": \"1.0.0\", \"severity\": \"breaks\","
                           " \"parties\": [{\"id\": \"com.example.peace\"}, {\"id\": \"com.example.fire\"}],"
                           " \"reason\": \"A peaceful world has no burning swords.\"}]}");

  source = nexus_filesystem_path_create(magic_binary);
  target = nexus_filesystem_path_create("packages/magic/magic.so");
  NEXUS_PROGRAM_CHECK(nexus_filesystem_file_copy(&source, &target));
  source = nexus_filesystem_path_create(fire_binary);
  target = nexus_filesystem_path_create("packages/fire/fire.so");
  NEXUS_PROGRAM_CHECK(nexus_filesystem_file_copy(&source, &target));

  c_application_seal(proteus, "packages/base", private_key);
  c_application_seal(proteus, "packages/magic", private_key);
  c_application_seal(proteus, "packages/fire", private_key);
  c_application_seal(proteus, "packages/peace", private_key);
}

/* One game session: start the plan's plugins, strike once, stop. */
static int64 c_application_strike(NexusDataArena *arena, const ConcordiaCatalog *catalog, const ConcordiaPlan *plan, PPluginLoader *loader) {
  NexusPath         journal = nexus_filesystem_path_create(JOURNAL);
  ConcordiaSession *session = NULL;
  ConcordiaIssues   issues;
  PPlugin          *magic;
  ExampleCombat     combat;
  int64             damage;

  NEXUS_PROGRAM_CHECK(concordia_session_start(catalog, plan, loader, &journal, &session));
  issues = concordia_session_issues_get(session);
  c_application_issues_print(arena, issues);
  c_application_check(issues.count == 0U, "every plugin starts");

  /* Concordia starts plugins; talking to them is plain Proteus. */
  magic = concordia_session_plugin_get(session, EXAMPLE_MAGIC);
  c_application_check(magic != NULL, "the magic plugin runs");
  NEXUS_PROGRAM_CHECK(PROTEUS_BIND(loader, magic, ExampleCombat, &combat));

  damage = ExampleCombat_strike(&combat, SWORD);
  NEXUS_PROGRAM_CHECK(nexus_stdio_stdout_write_formatted("  a strike does %d damage\n", (int)damage));

  NEXUS_PROGRAM_CHECK(concordia_session_stop(session));

  return damage;
}

int main(int argc, char **argv) {
  NexusDataArena arena;
  EchoRuntime   *echo = NULL;

  ProteusRuntime            *proteus;
  PPluginLoader             *loader;
  PPluginLoaderConfiguration loader_configuration = {0};

  byte            private_key[NEXUS_SIGNATURE_ED25519_PRIVATE_KEY_SIZE];
  ConcordiaSigner signer;
  ConcordiaTrust  trust;

  ConcordiaCatalog        *catalog;
  ConcordiaProfile         profile = {0};
  const ConcordiaPlan     *plan;
  const ConcordiaProposal *proposal;
  NexusPath                packages;
  uint32                   index;

  NexusPath   journal;
  const char *crashed = NULL;

  ConcordiaData       *data;
  const NexusJson     *damage;
  const ConcordiaStep *steps;
  uint32               step_count;

  NexusPath        local;
  NexusPath        tweaks;
  NexusPath        patch_file;
  const NexusJson *one = NULL;

  ConcordiaOverride override;
  ConcordiaProfile  saved = {0};
  NexusPath         profile_path;
  boolean           found    = FALSE;
  boolean           resolved = FALSE;

  c_application_check(argc == 3, "usage: c_application <magic plugin> <fire plugin>");
  nexus_data_arena_initialize(&arena);

  /* The application owns Proteus: Concordia only borrows the loader. */
  NEXUS_PROGRAM_CHECK(echo_runtime_create(NULL, &echo));
  NEXUS_PROGRAM_CHECK(echo_runtime_start(echo));
  proteus = proteus_runtime_create(echo, NULL);
  loader  = proteus_plugin_loader_create(proteus, loader_configuration);

  /* To call a plugin later, say so before any plugin loads. Optional, as most plugins do not serve it. */
  PROTEUS_REQUIRE(loader, ExampleCombat, NULL, PROTEUS_OPTIONAL);

  c_application_say("1. Seal the packages with an author's key");
  NEXUS_PROGRAM_CHECK(nexus_signature_ed25519_keypair_generate(private_key, signer.public_key));
  c_application_packages_write(proteus, private_key, argv[1], argv[2]);

  c_application_say("2. Verify them into a catalog");
  signer.identifiers   = "com.example.*";
  trust.signers        = &signer;
  trust.signer_count   = 1U;
  trust.allow_unsigned = FALSE;
  catalog              = concordia_catalog_create(&arena);
  packages             = nexus_filesystem_path_create("packages");
  NEXUS_PROGRAM_CHECK(concordia_catalog_directory_add(catalog, &packages, &trust));
  c_application_issues_print(&arena, concordia_catalog_issues_get(catalog));
  c_application_check(concordia_catalog_package_count(catalog) == 4U, "four packages are accepted");

  c_application_say("3. The user enables only the fire mod");
  concordia_profile_enable(&arena, &profile, "com.example.fire", NULL);
  plan = concordia_plan_compute(&arena, catalog, &profile);
  c_application_issues_print(&arena, plan->issues);
  c_application_check(plan->count == 0U, "fire cannot load alone");

  c_application_say("4. Ask for a profile that holds");
  proposal = concordia_proposal_compute(&arena, catalog, &profile, NULL);
  c_application_check(proposal->status == CPS_PROPOSED, "there is a proposal");

  for (index = 0U; index < proposal->change_count; index += 1U) {
    c_application_check(proposal->changes[index].kind == CCK_ENABLE, "the proposal only enables packages");
    NEXUS_PROGRAM_CHECK(nexus_stdio_stdout_write_formatted("  enable %s\n", proposal->changes[index].subject));
  }

  profile = proposal->profile;
  plan    = concordia_plan_compute(&arena, catalog, &profile);
  c_application_plan_print(catalog, plan);
  c_application_check(plan->count == 3U, "base, magic and fire load");

  c_application_say("5. Start the plugins and play");
  /* A game reads this first: it names the plugin that was starting if the last run died. */
  journal = nexus_filesystem_path_create(JOURNAL);
  NEXUS_PROGRAM_CHECK(concordia_journal_read(&arena, &journal, &crashed));
  c_application_check(crashed == NULL, "no start was cut short");
  c_application_check(c_application_strike(&arena, catalog, plan, loader) == 29, "(10 + 2) * 2 from the data, + 5 from the hook");

  c_application_say("6. Where does the damage in the data come from?");
  data   = concordia_data_compute(&arena, catalog, plan, NULL);
  damage = concordia_data_field_get(data, "weapon", SWORD, "damage");
  c_application_check(concordia_data_issues_get(data).count == 0U, "every patch applies");
  c_application_check(damage != NULL && damage->integer == 24, "the patched damage is 24");
  steps = concordia_data_history_get(data, "weapon", SWORD, "damage", &step_count);
  c_application_check(step_count == 3U, "three packages touched it");

  for (index = 0U; index < step_count; index += 1U) {
    NEXUS_PROGRAM_CHECK(
        nexus_stdio_stdout_write_formatted("  %s (%s) -> %d\n", steps[index].package, steps[index].patch_file, (int)steps[index].result->integer));
  }

  c_application_say("7. The user's own tweak, in a local package");
  local  = nexus_filesystem_path_create("local");
  tweaks = nexus_filesystem_path_create("local/tweaks");
  NEXUS_PROGRAM_CHECK(concordia_package_local_create(&tweaks, "com.example.tweaks"));
  NEXUS_PROGRAM_CHECK(concordia_catalog_local_add(catalog, &local));
  concordia_profile_enable(&arena, &profile, "com.example.tweaks", NULL);

  patch_file = nexus_filesystem_path_create("local/tweaks/patches/local.json");
  NEXUS_PROGRAM_CHECK(nexus_json_parse(&arena, "1", 1U, &one));
  NEXUS_PROGRAM_CHECK(concordia_patch_append(&patch_file, COP_ADD, "weapon", SWORD, "damage", one));
  NEXUS_PROGRAM_CHECK(concordia_catalog_package_reload(catalog, "com.example.tweaks"));

  /*
  A local package requires nothing, so among the mods only the bytes of its
  identifier place it. Say that it patches after fire, whatever it is called.
  */
  override.kind    = COK_ORDER_AFTER;
  override.subject = "com.example.tweaks";
  override.other   = "com.example.fire";
  concordia_profile_override_add(&arena, &profile, &override);

  plan = concordia_plan_compute(&arena, catalog, &profile);
  c_application_plan_print(catalog, plan);
  c_application_check(c_application_strike(&arena, catalog, plan, loader) == 30, "one more than before");

  c_application_say("8. A clash, and the user overruling it");
  concordia_profile_enable(&arena, &profile, "com.example.peace", NULL);
  plan = concordia_plan_compute(&arena, catalog, &profile);
  c_application_issues_print(&arena, plan->issues);
  c_application_check(plan->count == 4U, "peace, enabled last, is left out");

  for (index = 0U; index < plan->issues.count; index += 1U) {
    const ConcordiaIssue *issue = &plan->issues.items[index];

    if (issue->kind == CIK_INCOMPATIBLE && concordia_issue_override_get(issue, &override)) {
      concordia_profile_override_add(&arena, &profile, &override);
      resolved = TRUE;
    }
  }

  c_application_check(resolved, "the clash can be ignored");
  plan = concordia_plan_compute(&arena, catalog, &profile);
  c_application_issues_print(&arena, plan->issues);
  c_application_check(plan->count == 5U, "everything loads");

  c_application_say("9. Keep the choice for the next run");
  profile_path = nexus_filesystem_path_create("profile.json");
  NEXUS_PROGRAM_CHECK(concordia_profile_write(&profile_path, &profile));
  NEXUS_PROGRAM_CHECK(concordia_profile_read(&arena, &profile_path, &saved, &found));
  c_application_check(found && saved.enabled_count == profile.enabled_count && saved.override_count == 2U, "the profile reads back");
  plan = concordia_plan_compute(&arena, catalog, &saved);
  c_application_check(c_application_strike(&arena, catalog, plan, loader) == 30, "the saved profile plays the same");

  proteus_plugin_loader_destroy(loader);
  proteus_runtime_destroy(proteus);
  NEXUS_PROGRAM_CHECK(echo_runtime_close(echo));
  echo_runtime_destroy(echo);
  nexus_data_arena_release(&arena);
  c_application_say("done");

  return 0;
}
