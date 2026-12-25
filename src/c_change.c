#include <nexus.h>

#include "../concordia.h"

#define C_CHANGE_ENABLE             "Enable package %s."
#define C_CHANGE_ENABLE_AT          "Enable package %s at version %s."
#define C_CHANGE_DISABLE            "Disable package %s."
#define C_CHANGE_VERSION            "Change package %s from version %s to %s."
#define C_CHANGE_PROVIDER           "Choose package %s to provide %s."
#define C_CHANGE_PROVIDER_INSTEAD   "Choose package %s instead of %s to provide %s."
#define C_CHANGE_INCOMPATIBILITY    "Ignore incompatibility %s."
#define C_CHANGE_INCOMPATIBILITY_AT "Ignore incompatibility %s at version %s."
#define C_CHANGE_IGNORE_VERSION     "Let package %s accept the version of %s that is there."
#define C_CHANGE_RESOLVER           "Switch off what package %s resolves."
#define C_CHANGE_ORDER              "Load package %s after %s."

/* Summary: the sentence of a CCK_OVERRIDE, which says what its override does. */
static const char *c_change_override_format(NexusDataArena *arena, const ConcordiaChange *change) {
  switch (change->override_kind) {
  case COK_IGNORE_INCOMPATIBILITY:
    return change->to == NULL ? nexus_data_arena_string_format(arena, C_CHANGE_INCOMPATIBILITY, change->subject)
                              : nexus_data_arena_string_format(arena, C_CHANGE_INCOMPATIBILITY_AT, change->subject, change->to);
  case COK_IGNORE_VERSION:
    NEXUS_PROGRAM_PRECONDITION(change->to != NULL, "concordia_change_format: an override without its \"other\"");

    return nexus_data_arena_string_format(arena, C_CHANGE_IGNORE_VERSION, change->subject, change->to);
  case COK_IGNORE_RESOLVER:
    return nexus_data_arena_string_format(arena, C_CHANGE_RESOLVER, change->subject);
  case COK_CHOOSE_PROVIDER:
    NEXUS_PROGRAM_PRECONDITION(change->to != NULL, "concordia_change_format: an override without its \"other\"");

    return nexus_data_arena_string_format(arena, C_CHANGE_PROVIDER, change->to, change->subject);
  case COK_ORDER_AFTER:
    NEXUS_PROGRAM_PRECONDITION(change->to != NULL, "concordia_change_format: an override without its \"other\"");

    return nexus_data_arena_string_format(arena, C_CHANGE_ORDER, change->subject, change->to);
  default:
    NEXUS_PROGRAM_PANIC("unknown ConcordiaOverrideKind %u", (uint32)change->override_kind);
  }

  return NULL;
}

const char *concordia_change_format(NexusDataArena *arena, const ConcordiaChange *change) {
  NEXUS_PROGRAM_PRECONDITION(arena != NULL && change != NULL && change->subject != NULL, "concordia_change_format: NULL argument");

  switch (change->kind) {
  case CCK_ENABLE:
    return change->to == NULL ? nexus_data_arena_string_format(arena, C_CHANGE_ENABLE, change->subject)
                              : nexus_data_arena_string_format(arena, C_CHANGE_ENABLE_AT, change->subject, change->to);
  case CCK_DISABLE:
    return nexus_data_arena_string_format(arena, C_CHANGE_DISABLE, change->subject);
  case CCK_VERSION:
    NEXUS_PROGRAM_PRECONDITION(change->from != NULL && change->to != NULL, "concordia_change_format: a version change without its versions");

    return nexus_data_arena_string_format(arena, C_CHANGE_VERSION, change->subject, change->from, change->to);
  case CCK_PROVIDER:
    NEXUS_PROGRAM_PRECONDITION(change->to != NULL, "concordia_change_format: a provider change without a provider");

    return change->from == NULL ? nexus_data_arena_string_format(arena, C_CHANGE_PROVIDER, change->to, change->subject)
                                : nexus_data_arena_string_format(arena, C_CHANGE_PROVIDER_INSTEAD, change->to, change->from, change->subject);
  case CCK_OVERRIDE:
    return c_change_override_format(arena, change);
  default:
    NEXUS_PROGRAM_PANIC("unknown ConcordiaChangeKind %u", (uint32)change->kind);
  }

  return NULL;
}
