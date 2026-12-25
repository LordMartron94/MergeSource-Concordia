/*
The fire plugin: it extends the magic plugin through its hook point.
*/
#include <nexus.h>
#include <proteus_plugin_api.h>

#include "../concordia.h"

#include "c_application.h"

PROTEUS_IMPORT_DEFINE(ConcordiaHooks);

/* Written by Concordia once every plugin has started, so it must stay put. */
static ConcordiaFunction *fire_next;

static int64 fire_damage(int64 damage) {
  return ((ExampleDamageFn *)fire_next)(damage) + 5;
}

static NexusError *fire_load(const ProteusState *state, void **out_user_data) {
  boolean added;

  (void)state;
  *out_user_data = NULL;

  /* The point must also be listed under "hooks" in the manifest. */
  added = ConcordiaHooks_hook_add(&ConcordiaHooks_import, EXAMPLE_DAMAGE_POINT, (ConcordiaFunction *)fire_damage, &fire_next);

  if (!added) {
    return PROTEUS_PLUGIN_FAILURE("the damage hook was refused");
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

static const ProteusPluginLifecycle fire_lifecycle = {fire_load, NULL, NULL, NULL};

#define FIRE_REQUIRES(R) R(ConcordiaHooks, PROTEUS_REQUIRED, PROTEUS_VERSION_COMPATIBLE(PROTEUS_VERSION(1, 0, 0)))

PROTEUS_PLUGIN_DEFINE("Example fire", "com.example.fire", PROTEUS_VERSION(1, 0, 0), FIRE_REQUIRES, PROTEUS_NO_INTERFACES, fire_lifecycle);
