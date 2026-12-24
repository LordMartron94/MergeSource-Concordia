#include <nexus.h>
#include <proteus.h>

#include "../concordia.h"
#include "./c_internal.h"

/* One package of the plan. */
typedef struct CSessionEntry {
  const ConcordiaPackage *package; /* the catalog's */
  PPlugin                *plugin;  /* NULL for content alone and for a package that did not start */
} CSessionEntry;

struct ConcordiaSession {
  NexusDataArena arena;
  PPluginLoader *loader;

  CSessionEntry *entries; /* in plan order */
  uint32         entry_count;

  ConcordiaIssue *issues;
  uint32          issue_count;
  uint32          issue_capacity;
};

/* Summary: TRUE when name is the package's identifier or a name it provides. */
static boolean c_session_package_is_named(const ConcordiaPackage *package, const char *name) {
  const NexusJson *provides = nexus_json_member_get(package->manifest, C_MEMBER_PROVIDES);
  uint32           i;

  if (nexus_strings_string_equals(package->identifier, name)) {
    return TRUE;
  }

  for (i = 0U; provides != NULL && i < provides->count; i++) {
    if (nexus_strings_string_equals(nexus_json_member_text_get(provides->items[i], C_MEMBER_NAME), name)) {
      return TRUE;
    }
  }

  return FALSE;
}

/* Summary: TRUE when the consumer's manifest requires or uses the provider. */
static boolean c_session_package_depends(const ConcordiaPackage *consumer, const ConcordiaPackage *provider) {
  static const char *const members[] = {C_MEMBER_REQUIRES, C_MEMBER_USES};

  const NexusJson *entries;
  uint32           member;
  uint32           i;

  for (member = 0U; member < 2U; member++) {
    entries = nexus_json_member_get(consumer->manifest, members[member]);

    for (i = 0U; entries != NULL && i < entries->count; i++) {
      if (c_session_package_is_named(provider, nexus_json_member_text_get(entries->items[i], C_MEMBER_ID))) {
        return TRUE;
      }
    }
  }

  return FALSE;
}

/* Summary: TRUE when the started plugin exports the interface. */
static boolean c_session_plugin_provides(ConcordiaSession *session, PPlugin *plugin, const char *interface_identifier) {
  ProteusPluginInterface declared;
  uint32                 count = proteus_plugin_loader_plugin_interface_count_get(session->loader, plugin);
  uint32                 i;

  for (i = 0U; i < count; i++) {
    declared = proteus_plugin_loader_plugin_interface_get(session->loader, plugin, i);

    if (declared.direction == PROTEUS_INTERFACE_PROVIDES && nexus_strings_string_equals(declared.declaration.identifier, interface_identifier)) {
      return TRUE;
    }
  }

  return FALSE;
}

/*
Summary: connects each interface the admitted plugin of entry number requires to
  the last started package it depends on that exports it. Returns the first
  refusal, which the caller heeds only if the plugin then misses an interface:
  one the host offers is refused too.
*/
static NexusError *c_session_plugin_connect(ConcordiaSession *session, uint32 number) {
  const CSessionEntry   *entry   = &session->entries[number];
  NexusError            *refusal = NEXUS_PROGRAM_ERROR_SUCCESS();
  NexusError            *error;
  ProteusPluginInterface declared;
  uint32                 count = proteus_plugin_loader_plugin_interface_count_get(session->loader, entry->plugin);
  uint32                 i;
  uint32                 other;

  for (i = 0U; i < count; i++) {
    declared = proteus_plugin_loader_plugin_interface_get(session->loader, entry->plugin, i);

    if (declared.direction != PROTEUS_INTERFACE_REQUIRES) {
      continue;
    }

    for (other = number; other > 0U; other--) {
      const CSessionEntry *provider = &session->entries[other - 1U];

      if (provider->plugin == NULL || !c_session_package_depends(entry->package, provider->package) ||
          !c_session_plugin_provides(session, provider->plugin, declared.declaration.identifier)) {
        continue;
      }

      error = proteus_plugin_loader_plugin_connect(session->loader, provider->plugin, entry->plugin, declared.declaration.identifier);

      if (refusal->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
        refusal = error;
      }

      break;
    }
  }

  return refusal;
}

/* Summary: admits, connects and starts the binary of entry number. */
static NexusError *c_session_plugin_start(ConcordiaSession *session, uint32 number) {
  CSessionEntry          *entry   = &session->entries[number];
  const ConcordiaPackage *package = entry->package;
  NexusPath               binary  = nexus_filesystem_path_create(package->directory);
  NexusError             *error;
  byte                    digest[NEXUS_HASH_SHA256_SIZE];

  nexus_filesystem_path_join(&binary, nexus_json_member_text_get(package->manifest, C_MEMBER_BINARY));

  if (!nexus_hash_digest_parse(nexus_json_member_text_get(nexus_json_member_get(package->manifest, C_MEMBER_FILES),
                                                          nexus_json_member_text_get(package->manifest, C_MEMBER_BINARY)),
                               digest, NEXUS_SIZEOF(digest))) {
    NEXUS_PROGRAM_PANIC("a verified package has no digest of its binary");
  }

  proteus_plugin_loader_trusted_hash_add(session->loader, digest, package->identifier, package->version);
  error = proteus_plugin_loader_plugin_admit(session->loader, &binary, &entry->plugin);

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    return error;
  }

  (void)c_session_plugin_connect(session, number);

  return proteus_plugin_loader_plugin_start(session->loader, entry->plugin);
}

NexusError *concordia_session_start(const ConcordiaCatalog *catalog, const ConcordiaPlan *plan, PPluginLoader *loader, const NexusPath *journal,
                                    ConcordiaSession **out_session) {
  ConcordiaSession *session;
  NexusError       *error;
  uint32            i;

  NEXUS_PROGRAM_PRECONDITION(catalog != NULL && plan != NULL && loader != NULL && out_session != NULL, "concordia_session_start: NULL argument");
  (void)journal;

  *out_session = NULL;
  session      = (ConcordiaSession *)nexus_memory_allocate(NEXUS_SIZEOF(*session));
  nexus_memory_bytes_clear(session, NEXUS_SIZEOF(*session));
  nexus_data_arena_initialize(&session->arena);
  session->loader      = loader;
  session->entry_count = plan->count;
  session->entries     = (CSessionEntry *)nexus_data_arena_allocate(&session->arena, (uint_large)plan->count * NEXUS_SIZEOF(*session->entries));

  for (i = 0U; i < plan->count; i++) {
    session->entries[i].package = concordia_catalog_package_get(catalog, plan->order[i]);

    if (session->entries[i].package->has_binary) {
      error = c_session_plugin_start(session, i);

      if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
        return error;
      }
    }
  }

  *out_session = session;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

ConcordiaIssues concordia_session_issues_get(const ConcordiaSession *session) {
  ConcordiaIssues issues;

  NEXUS_PROGRAM_PRECONDITION(session != NULL, "concordia_session_issues_get: NULL session");

  issues.items = session->issues;
  issues.count = session->issue_count;

  return issues;
}

PPlugin *concordia_session_plugin_get(const ConcordiaSession *session, const char *identifier) {
  uint32 i;

  NEXUS_PROGRAM_PRECONDITION(session != NULL && identifier != NULL, "concordia_session_plugin_get: NULL argument");

  for (i = 0U; i < session->entry_count; i++) {
    if (nexus_strings_string_equals(session->entries[i].package->identifier, identifier)) {
      return session->entries[i].plugin;
    }
  }

  return NULL;
}

NexusError *concordia_session_stop(ConcordiaSession *session) {
  NexusError *error;
  uint32      i;

  NEXUS_PROGRAM_PRECONDITION(session != NULL, "concordia_session_stop: NULL session");

  for (i = session->entry_count; i > 0U; i--) {
    if (session->entries[i - 1U].plugin == NULL) {
      continue;
    }

    error = proteus_plugin_loader_plugin_destroy(session->loader, session->entries[i - 1U].plugin);

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }

    session->entries[i - 1U].plugin = NULL;
  }

  nexus_data_arena_release(&session->arena);
  nexus_memory_deallocate(session);

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}
