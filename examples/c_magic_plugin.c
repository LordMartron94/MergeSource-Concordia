/*
The magic plugin: it owns a hook point, reads patched values and serves the
application. Built as a shared object; see c_application.c.
*/
#include <nexus.h>
#include <proteus_plugin_api.h>

#include "../concordia.h"

#include "c_application.h"

PROTEUS_IMPORT_DEFINE(ConcordiaHooks);
PROTEUS_IMPORT_DEFINE(ConcordiaValues);

/* The end of the chain: what happens when nobody hooks the point. */
static int64 magic_damage(int64 damage) {
  return damage;
}

static int64 magic_strike(void *context, const char *weapon) {
  const NexusJson *damage;
  ExampleDamageFn *chain;

  (void)context;

  /* Both of these give NULL until the whole session has started. */
  damage = ConcordiaValues_field_get(&ConcordiaValues_import, EXAMPLE_WEAPON, weapon, EXAMPLE_DAMAGE);
  chain  = (ExampleDamageFn *)ConcordiaHooks_point_get(&ConcordiaHooks_import, EXAMPLE_DAMAGE_POINT);

  if (damage == NULL || damage->kind != NJK_NUMBER || chain == NULL) {
    return -1;
  }

  return chain(damage->integer);
}

PROTEUS_EXPORT_DEFINE(ExampleCombat) = {NULL, magic_strike};

static NexusError *magic_load(const ProteusState *state, void **out_user_data) {
  (void)state;
  *out_user_data = NULL;

  /* A point is declared here, and listed under "declares" in the manifest. */
  ConcordiaHooks_point_declare(&ConcordiaHooks_import, EXAMPLE_DAMAGE_POINT, (ConcordiaFunction *)magic_damage);

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

static const ProteusPluginLifecycle magic_lifecycle = {magic_load, NULL, NULL, NULL};

#define MAGIC_REQUIRES(R)                                                                                                                            \
  R(ConcordiaHooks, PROTEUS_REQUIRED, PROTEUS_VERSION_COMPATIBLE(PROTEUS_VERSION(1, 0, 0)))                                                          \
  R(ConcordiaValues, PROTEUS_REQUIRED, PROTEUS_VERSION_COMPATIBLE(PROTEUS_VERSION(1, 0, 0)))
#define MAGIC_PROVIDES(P) P(ExampleCombat)

/* The identifier and version must be those of the package's manifest. */
PROTEUS_PLUGIN_DEFINE("Example magic", EXAMPLE_MAGIC, PROTEUS_VERSION(1, 0, 0), MAGIC_REQUIRES, MAGIC_PROVIDES, magic_lifecycle);
