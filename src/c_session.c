#include <nexus.h>
#include <proteus.h>
#include <proteus_plugin_api.h>

#include "../concordia.h"
#include "./c_internal.h"

/* One package of the plan. */
typedef struct CSessionEntry {
  const ConcordiaPackage *package; /* the catalog's */
  PPlugin                *plugin;  /* NULL for content alone and for a package that did not start */
  const char             *cause;   /* NULL for a package that loaded, else whose failure left it out */
} CSessionEntry;

/*
The context of one plugin's concordia.hooks table: what arrives through it is
that plugin's, whoever calls.
*/
typedef struct CSessionCaller {
  ConcordiaSession *session;
  uint32            entry; /* of the plan; entry_count for a table of no planned plugin */
} CSessionCaller;

/*
The session and its callers live in the catalog's arena: they are the context of
tables that a plugin may still hold after the session stopped, when data is NULL
and nothing is starting. The rest lives in the session's own arena.
*/
struct ConcordiaSession {
  NexusDataArena arena;
  PPluginLoader *loader;

  const ConcordiaData *data; /* what plugins read; non-NULL once every plugin has started */

  CHooks  hooks;
  uint32  starting; /* the entry whose plugin is starting, whose points and hooks arrive */
  boolean is_starting;

  NexusDataList *entries; /* CSessionEntry, in plan order */
  NexusDataList *callers; /* CSessionCaller, one for each entry and one for no entry; never moved, plugins hold them */

  NexusDataList *issues; /* ConcordiaIssue */
};

static uint32 c_session_entry_count(const ConcordiaSession *session) {
  return (uint32)nexus_data_list_length_get(session->entries);
}

static CSessionEntry *c_session_entry_get(const ConcordiaSession *session, uint32 number) {
  return (CSessionEntry *)nexus_data_list_at(session->entries, number);
}

/* Summary: concordia.values, whose context is the session. */
static const NexusJson *c_session_field_get(void *context, const char *type, const char *record, const char *field) {
  const ConcordiaSession *session = (const ConcordiaSession *)context;

  NEXUS_PROGRAM_PRECONDITION(type != NULL && record != NULL && field != NULL, "concordia.values field_get: NULL argument");

  if (session->data == NULL) {
    return NULL;
  }

  return concordia_data_field_get(session->data, type, record, field);
}

static void c_session_issue_add(ConcordiaSession *session, const ConcordiaIssue *issue) {
  (void)nexus_data_list_append(session->issues, issue);
}

/* Summary: the warning that a hook or hook point of entry number was not taken. */
static void c_session_refuse(ConcordiaSession *session, ConcordiaIssueKind kind, uint32 number, const char *point, const char *fault) {
  ConcordiaIssue issue = c_issue_create(kind, c_session_entry_get(session, number)->package->identifier, NULL, fault);

  issue.is_warning = TRUE;
  issue.other      = nexus_data_arena_string_copy(&session->arena, point);
  c_session_issue_add(session, &issue);
}

/* Summary: TRUE when the manifest's "declares" lists the point. */
static boolean c_session_point_is_listed(const ConcordiaPackage *package, const char *point) {
  const NexusJson *declares = nexus_json_member_get(package->manifest, C_MEMBER_DECLARES);
  uint32           i;

  for (i = 0U; declares != NULL && i < declares->count; i++) {
    if (nexus_strings_string_equals(declares->items[i]->text, point)) {
      return TRUE;
    }
  }

  return FALSE;
}

/*
Summary: TRUE when the manifest's "hooks" lists the point; out_replaces says
  whether a listing of it replaces.
*/
static boolean c_session_hook_is_listed(const ConcordiaPackage *package, const char *point, boolean *out_replaces) {
  const NexusJson *hooks     = nexus_json_member_get(package->manifest, C_MEMBER_HOOKS);
  const NexusJson *replaces  = NULL;
  boolean          is_listed = FALSE;
  uint32           i;

  *out_replaces = FALSE;

  for (i = 0U; hooks != NULL && i < hooks->count; i++) {
    if (!nexus_strings_string_equals(nexus_json_member_text_get(hooks->items[i], C_MEMBER_POINT), point)) {
      continue;
    }

    is_listed     = TRUE;
    replaces      = nexus_json_member_get(hooks->items[i], C_MEMBER_REPLACES);
    *out_replaces = *out_replaces || (replaces != NULL && replaces->boolean_value);
  }

  return is_listed;
}

/* Summary: TRUE when name is the package's identifier or a name it provides. */
static boolean c_session_package_is_named(const ConcordiaPackage *package, const char *name) {
  return nexus_strings_string_equals(package->identifier, name) || c_manifest_provision_find(package, name) != NULL;
}

/* Summary: TRUE when the consumer's manifest requires or uses the provider. */
static boolean c_session_package_depends(const ConcordiaPackage *consumer, const ConcordiaPackage *provider) {
  static const char *const members[] = {C_MEMBER_REQUIRES, C_MEMBER_USES};

  const NexusJson *entries;
  uint32           member;
  uint32           i;

  for (member = 0U; member < NEXUS_SIZEOF(members) / NEXUS_SIZEOF(members[0]); member++) {
    entries = nexus_json_member_get(consumer->manifest, members[member]);

    for (i = 0U; entries != NULL && i < entries->count; i++) {
      if (c_session_package_is_named(provider, nexus_json_member_text_get(entries->items[i], C_MEMBER_ID))) {
        return TRUE;
      }
    }
  }

  return FALSE;
}

/* Summary: concordia.hooks, whose context is a caller of the session. */
static void c_session_point_declare(void *context, const char *point, ConcordiaFunction *original) {
  const CSessionCaller *caller  = (const CSessionCaller *)context;
  ConcordiaSession     *session = caller->session;
  const CHookPoint     *taken;
  CHookPoint            declared;
  const char           *fault = NULL;

  NEXUS_PROGRAM_PRECONDITION(point != NULL && original != NULL, "concordia.hooks point_declare: NULL argument");

  if (!session->is_starting || caller->entry == c_session_entry_count(session)) {
    return;
  }

  taken = c_hooks_point_find(&session->hooks, point);

  if (caller->entry != session->starting) {
    fault = "it was registered outside its own load";
  } else if (!c_session_point_is_listed(c_session_entry_get(session, caller->entry)->package, point)) {
    fault = "its manifest does not declare it";
  } else if (taken != NULL) {
    /* The point keeps its first function. */
    fault = taken->entry == caller->entry ? "it declares it already" : "another package declared it first";
  }

  if (fault != NULL) {
    c_session_refuse(session, CIK_HOOK_POINT_REFUSED, caller->entry, point, fault);

    return;
  }

  declared.name     = nexus_data_arena_string_copy(&session->arena, point);
  declared.original = original;
  declared.entry    = caller->entry;
  c_hooks_point_add(&session->hooks, &declared);
}

static boolean c_session_hook_add(void *context, const char *point, ConcordiaFunction *hook, ConcordiaFunction **out_next) {
  const CSessionCaller *caller  = (const CSessionCaller *)context;
  ConcordiaSession     *session = caller->session;
  const CHookPoint     *declared;
  CHook                 added;
  const char           *fault = NULL;

  NEXUS_PROGRAM_PRECONDITION(point != NULL && hook != NULL && out_next != NULL, "concordia.hooks hook_add: NULL argument");

  /* Once every plugin has started the chains are linked. */
  if (!session->is_starting || caller->entry == c_session_entry_count(session)) {
    return FALSE;
  }

  declared             = c_hooks_point_find(&session->hooks, point);
  added.is_replacement = FALSE;

  if (caller->entry != session->starting) {
    fault = "it was registered outside its own load";
  } else if (!c_session_hook_is_listed(c_session_entry_get(session, caller->entry)->package, point, &added.is_replacement)) {
    fault = "its manifest lists no hook on this point";
  } else if (declared == NULL) {
    fault = "no such point is declared";
  } else if (declared->entry != caller->entry && !c_session_package_depends(c_session_entry_get(session, caller->entry)->package,
                                                                            c_session_entry_get(session, declared->entry)->package)) {
    fault = "its package neither requires nor uses the point's owner";
  }

  if (fault != NULL) {
    c_session_refuse(session, CIK_HOOK_REFUSED, caller->entry, point, fault);

    return FALSE;
  }

  added.point    = declared->name;
  added.hook     = hook;
  added.out_next = out_next;
  added.entry    = caller->entry;
  c_hooks_add(&session->hooks, &added);

  return TRUE;
}

/* Summary: TRUE when entry number was told that its declaration of the point was refused. */
static boolean c_session_point_is_refused(const ConcordiaSession *session, uint32 number, const char *point) {
  uint_large i;

  for (i = 0U; i < nexus_data_list_length_get(session->issues); i++) {
    const ConcordiaIssue *issue = (const ConcordiaIssue *)nexus_data_list_at_const(session->issues, i);

    if (issue->kind == CIK_HOOK_POINT_REFUSED &&
        nexus_strings_string_equals(issue->package, c_session_entry_get(session, number)->package->identifier) &&
        nexus_strings_string_equals(issue->other, point)) {
      return TRUE;
    }
  }

  return FALSE;
}

static ConcordiaFunction *c_session_point_get(void *context, const char *point) {
  const CSessionCaller   *caller  = (const CSessionCaller *)context;
  const ConcordiaSession *session = caller->session;
  const CHookPoint       *declared;

  NEXUS_PROGRAM_PRECONDITION(point != NULL, "concordia.hooks point_get: NULL point");

  if (session->data == NULL) {
    return NULL;
  }

  declared = c_hooks_point_find(&session->hooks, point);

  /* A chain of another's function is none that a refused declarer can call. */
  if (declared != NULL && caller->entry < c_session_entry_count(session) && declared->entry != caller->entry &&
      c_session_point_is_refused(session, caller->entry, point)) {
    return NULL;
  }

  return c_hooks_head_get(&session->hooks, point);
}

/*
Summary: warns for each replacement of a point that another package replaced
  earlier: the later one, which is called first, wins.
*/
static void c_session_replacements_report(ConcordiaSession *session) {
  const CHook   *later;
  const CHook   *earlier;
  ConcordiaIssue issue;
  uint_large     i;
  uint_large     other;

  for (i = 0U; i < nexus_data_list_length_get(session->hooks.items); i++) {
    later = (const CHook *)nexus_data_list_at_const(session->hooks.items, i);

    for (other = i; other > 0U && later->is_replacement; other--) {
      earlier = (const CHook *)nexus_data_list_at_const(session->hooks.items, other - 1U);

      if (!earlier->is_replacement || earlier->entry == later->entry || !nexus_strings_string_equals(earlier->point, later->point)) {
        continue;
      }

      issue            = c_issue_create(CIK_HOOK_REPLACED_TWICE, c_session_entry_get(session, later->entry)->package->identifier,
                                        c_session_entry_get(session, earlier->entry)->package->identifier, later->point);
      issue.is_warning = TRUE;
      c_session_issue_add(session, &issue);

      break;
    }
  }
}

/*
Summary: offers on the loader what a session offers its plugins, with the hooks
  table of entry number, which the next plugin to load keeps. What is offered
  here is withdrawn below.
*/
static void c_session_interfaces_offer(ConcordiaSession *session, uint32 number) {
  ConcordiaValues values;
  ConcordiaHooks  hooks;

  values.context   = session;
  values.field_get = c_session_field_get;
  PROTEUS_PROVIDE(session->loader, ConcordiaValues, &values);

  hooks.context       = nexus_data_list_at(session->callers, number);
  hooks.point_declare = c_session_point_declare;
  hooks.hook_add      = c_session_hook_add;
  hooks.point_get     = c_session_point_get;
  PROTEUS_PROVIDE(session->loader, ConcordiaHooks, &hooks);
}

/* Summary: takes back the offers, whose context is the session that is going. */
static void c_session_interfaces_withdraw(ConcordiaSession *session) {
  (void)proteus_plugin_loader_interface_withdraw(session->loader, CONCORDIA_VALUES_IDENTIFIER);
  (void)proteus_plugin_loader_interface_withdraw(session->loader, CONCORDIA_HOOKS_IDENTIFIER);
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
  const CSessionEntry   *entry   = c_session_entry_get(session, number);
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
      const CSessionEntry *provider = c_session_entry_get(session, other - 1U);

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

/* Summary: the first error of a chain that says something: a forwarding marker has no message. */
static const NexusError *c_session_error_said(const NexusError *error) {
  for (;;) {
    if (error->code != GLOBAL_NEXUS_ERROR_FORWARD || error->contained_error == NULL) {
      break;
    }

    error = error->contained_error;
  }

  return error;
}

/* Summary: what an error says, and what its root says when that is another. */
static const char *c_session_error_describe(NexusDataArena *arena, const NexusError *error) {
  const NexusError *said = c_session_error_said(error);
  const NexusError *root;

  for (root = said;; root = root->contained_error) {
    if (root->contained_error == NULL) {
      break;
    }
  }

  return root == said ? nexus_data_arena_string_copy(arena, said->message)
                      : nexus_data_arena_string_format(arena, "%s: %s", said->message, root->message);
}

/*
Summary: admits the binary of an entry: the image the loader reads must have the
  manifest's digest, by which it is trusted for this one admission. What is
  wrong with it is in out_fault.
*/
static void c_session_plugin_admit(ConcordiaSession *session, CSessionEntry *entry, const char **out_fault) {
  const ConcordiaPackage *package = entry->package;
  const char             *name    = nexus_json_member_text_get(package->manifest, C_MEMBER_BINARY);

  NexusPath   binary;
  byte        listed[NEXUS_HASH_SHA256_SIZE];
  boolean     was_trusted;
  NexusError *error;

  *out_fault = NULL;

  if (!nexus_hash_digest_parse(nexus_json_member_text_get(nexus_json_member_get(package->manifest, C_MEMBER_FILES), name), listed,
                               NEXUS_SIZEOF(listed))) {
    NEXUS_PROGRAM_PANIC("a verified package has no digest of its binary");
  }

  /* Verification walked the directory, so the binary's path fits. */
  binary = nexus_filesystem_path_create(package->directory);
  nexus_filesystem_path_join(&binary, name);

  was_trusted = proteus_plugin_loader_trusted_hash_contains(session->loader, listed, package->identifier, package->version);

  if (!was_trusted) {
    proteus_plugin_loader_trusted_hash_add(session->loader, listed, package->identifier, package->version);
  }

  error = proteus_plugin_loader_plugin_admit_digest(session->loader, &binary, listed, &entry->plugin);

  if (!was_trusted) {
    (void)proteus_plugin_loader_trusted_hash_remove(session->loader, listed, package->identifier, package->version);
  }

  if (error->code == GLOBAL_PROTEUS_LIBRARY_DIGEST_MISMATCH) {
    *out_fault = nexus_data_arena_string_format(&session->arena, "\"%s\" differs from its hash", name);
  } else if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    *out_fault = c_session_error_describe(&session->arena, error);
  }
}

/* Summary: what the admitted plugin declares against what its manifest says, or NULL. */
static const char *c_session_plugin_check(ConcordiaSession *session, const CSessionEntry *entry) {
  const ConcordiaPackage *package  = entry->package;
  const NexusJson        *recorded = nexus_json_member_get(package->manifest, C_MEMBER_INTERFACES);
  NexusStringBuilder      declared;
  NexusStringBuilder      listed;
  NexusJsonWriter         declared_writer;
  NexusJsonWriter         listed_writer;
  NexusError             *error;
  const char             *fault;

  fault = c_interfaces_identity_check(session->loader, entry->plugin, package->identifier, package->version);

  if (fault != NULL) {
    return fault;
  }

  if (recorded == NULL) {
    return "the binary's interfaces differ from the manifest's";
  }

  /* Both are written the same way, so equal records are equal text. */
  declared        = nexus_strings_string_builder_create_growable(0U);
  listed          = nexus_strings_string_builder_create_growable(0U);
  declared_writer = nexus_json_writer_create(&declared);
  listed_writer   = nexus_json_writer_create(&listed);
  c_interfaces_write(&declared_writer, session->loader, entry->plugin);
  nexus_json_writer_value(&listed_writer, recorded);
  error = nexus_json_writer_finish(&declared_writer);

  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
    error = nexus_json_writer_finish(&listed_writer);
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    fault = c_session_error_describe(&session->arena, error);
  } else if (!nexus_strings_string_equals(nexus_strings_string_builder_string_get(&declared), nexus_strings_string_builder_string_get(&listed))) {
    fault = "the binary's interfaces differ from the manifest's";
  }

  nexus_strings_string_builder_destroy(&declared);
  nexus_strings_string_builder_destroy(&listed);

  return fault;
}

/*
Summary: admits, checks, connects and starts the binary of entry number, naming
  it in the journal (may be NULL) before it starts. What is wrong with the
  package is in out_fault; a plugin that did not start stays in the entry, for
  the caller to destroy. An error is the journal's.
*/
static NexusError *c_session_plugin_start(ConcordiaSession *session, uint32 number, const NexusPath *journal, const char **out_fault) {
  CSessionEntry *entry = c_session_entry_get(session, number);
  NexusError    *refusal;
  NexusError    *error;

  c_session_plugin_admit(session, entry, out_fault);

  if (*out_fault == NULL) {
    *out_fault = c_session_plugin_check(session, entry);
  }

  if (*out_fault != NULL) {
    return NEXUS_PROGRAM_ERROR_SUCCESS();
  }

  refusal = c_session_plugin_connect(session, number);

  if (journal != NULL) {
    error = nexus_filesystem_text_write(journal, entry->package->identifier, nexus_strings_string_length_get(entry->package->identifier));

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }
  }

  session->starting    = number;
  session->is_starting = TRUE;
  c_session_interfaces_offer(session, number);
  error                = proteus_plugin_loader_plugin_start(session->loader, entry->plugin);
  session->is_starting = FALSE;

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    /* A missing interface is better explained by why it was not connected. */
    if (error->code == GLOBAL_PROTEUS_LIBRARY_MISSING_INTERFACE && refusal->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      error = refusal;
    }

    *out_fault = c_session_error_describe(&session->arena, error);
  }

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

/*
Summary: TRUE when the plan says that a forced order runs against this
  requirement of entry number, so what meets it starts later.
*/
static boolean c_session_requirement_is_waived(const ConcordiaSession *session, uint32 number, const ConcordiaIssues *planned, const char *name) {
  uint32 i;
  uint32 other;

  for (i = 0U; i < planned->count; i++) {
    const ConcordiaIssue *issue = &planned->items[i];

    if (issue->kind != CIK_CYCLE || !issue->is_overridden ||
        !nexus_strings_string_equals(issue->package, c_session_entry_get(session, number)->package->identifier)) {
      continue;
    }

    for (other = number + 1U; other < c_session_entry_count(session); other++) {
      const ConcordiaPackage *later = c_session_entry_get(session, other)->package;

      if (nexus_strings_string_equals(later->identifier, issue->other) && c_session_package_is_named(later, name)) {
        return TRUE;
      }
    }
  }

  return FALSE;
}

/*
Summary: TRUE when every requirement of entry number loaded. Otherwise the entry
  is left out, which becomes an issue naming the requirement and the root.
*/
static boolean c_session_requirements_check(ConcordiaSession *session, uint32 number, const ConcordiaIssues *planned) {
  CSessionEntry   *entry    = c_session_entry_get(session, number);
  const NexusJson *required = nexus_json_member_get(entry->package->manifest, C_MEMBER_REQUIRES);
  ConcordiaIssue   issue;
  const char      *name;
  const char      *cause;
  boolean          has_loaded;
  uint32           i;
  uint32           other;

  for (i = 0U; required != NULL && i < required->count; i++) {
    name       = nexus_json_member_text_get(required->items[i], C_MEMBER_ID);
    cause      = NULL;
    has_loaded = FALSE;

    /* What a package provides itself meets its own requirement. */
    if (!nexus_strings_string_equals(entry->package->identifier, name) && c_manifest_provision_find(entry->package, name) != NULL) {
      continue;
    }

    /* One of several providers of a name is enough. */
    for (other = 0U; other < number; other++) {
      const CSessionEntry *met = c_session_entry_get(session, other);

      if (!c_session_package_is_named(met->package, name)) {
        continue;
      }

      has_loaded = has_loaded || met->cause == NULL;
      cause      = cause == NULL ? met->cause : cause;
    }

    if (has_loaded || (cause == NULL && c_session_requirement_is_waived(session, number, planned, name))) {
      continue;
    }

    entry->cause = cause != NULL ? cause : nexus_data_arena_string_copy(&session->arena, name);
    issue        = c_issue_create(CIK_REQUIREMENT_LEFT_OUT, entry->package->identifier, nexus_data_arena_string_copy(&session->arena, name), NULL);
    issue.cause  = entry->cause;
    c_session_issue_add(session, &issue);

    return FALSE;
  }

  return TRUE;
}

/* Summary: an issue for a plugin that did not start, which is released. */
static NexusError *c_session_entry_fail(ConcordiaSession *session, uint32 number, const char *detail) {
  CSessionEntry *entry = c_session_entry_get(session, number);
  ConcordiaIssue issue;
  NexusError    *error = NEXUS_PROGRAM_ERROR_SUCCESS();

  issue = c_issue_create(CIK_LOAD_FAILED, entry->package->identifier, NULL, detail);
  c_session_issue_add(session, &issue);
  entry->cause = entry->package->identifier;

  /* Its points and hooks are code of the image that is about to be released. */
  c_hooks_forget(&session->hooks, number);

  if (entry->plugin != NULL) {
    error = proteus_plugin_loader_plugin_destroy(session->loader, entry->plugin);

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS) {
      entry->plugin = NULL;
    }
  }

  return error;
}

NexusError *concordia_session_start(const ConcordiaCatalog *catalog, const ConcordiaPlan *plan, PPluginLoader *loader, const NexusPath *journal,
                                    ConcordiaSession **out_session) {
  ConcordiaSession *session;
  NexusError       *error = NEXUS_PROGRAM_ERROR_SUCCESS();
  NexusError       *stop_error;
  const char       *fault;
  uint32            i;

  NEXUS_PROGRAM_PRECONDITION(catalog != NULL && plan != NULL && loader != NULL && out_session != NULL, "concordia_session_start: NULL argument");

  *out_session = NULL;

  /* One session's stop would withdraw the other's offers, which are by name. */
  if (proteus_plugin_loader_interface_is_offered(loader, CONCORDIA_VALUES_IDENTIFIER) ||
      proteus_plugin_loader_interface_is_offered(loader, CONCORDIA_HOOKS_IDENTIFIER)) {
    return NEXUS_PROGRAM_ERROR_FAILURE(GLOBAL_CONCORDIA_LIBRARY_LOADER_TAKEN,
                                       "the loader already offers concordia.values or concordia.hooks, so it takes no session");
  }

  session = (ConcordiaSession *)nexus_data_arena_allocate(c_catalog_arena_get(catalog), NEXUS_SIZEOF(*session));
  nexus_memory_bytes_clear(session, NEXUS_SIZEOF(*session));
  nexus_data_arena_initialize(&session->arena);
  session->loader  = loader;
  session->entries = nexus_data_list_create_in_arena(&session->arena, NEXUS_SIZEOF(CSessionEntry), plan->count);
  session->issues  = nexus_data_list_create_in_arena(&session->arena, NEXUS_SIZEOF(ConcordiaIssue), 0U);
  session->callers = nexus_data_list_create_in_arena(c_catalog_arena_get(catalog), NEXUS_SIZEOF(CSessionCaller), (uint_large)plan->count + 1U);
  c_hooks_initialize(&session->arena, &session->hooks);

  for (i = 0U; i <= plan->count; i++) {
    CSessionCaller caller;

    caller.session = session;
    caller.entry   = i;
    (void)nexus_data_list_append(session->callers, &caller);
  }

  for (i = 0U; i < plan->count; i++) {
    CSessionEntry entry;

    entry.package = concordia_catalog_package_get(catalog, plan->order[i]);
    entry.plugin  = NULL;
    entry.cause   = NULL;
    (void)nexus_data_list_append(session->entries, &entry);
  }

  c_session_interfaces_offer(session, plan->count);

  for (i = 0U; i < plan->count; i++) {
    if (!c_session_requirements_check(session, i, &plan->issues) || !c_session_entry_get(session, i)->package->has_binary) {
      continue;
    }

    error = c_session_plugin_start(session, i, journal, &fault);

    if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && fault != NULL) {
      error = c_session_entry_fail(session, i, fault);
    }

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      break;
    }
  }

  /* Nothing is starting any more, which also settles what an earlier run left. */
  if (error->code == GLOBAL_NEXUS_ERROR_SUCCESS && journal != NULL) {
    error = nexus_filesystem_text_write(journal, "", 0U);
  }

  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    stop_error = concordia_session_stop(session);

    /* A plugin that does not unload is the worse failure, and leaves the caller a session to stop. */
    if (stop_error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      *out_session = session;

      return NEXUS_PROGRAM_ERRORS_WRAP(error, c_session_error_said(stop_error)->code, "the start failed, and a plugin did not unload: %s",
                                       c_session_error_said(stop_error)->message);
    }

    return error;
  }

  /* Whatever loads from now on belongs to no entry. */
  c_session_interfaces_offer(session, plan->count);

  /* Every plugin has started, so the chains are complete and what failed to start patches nothing. */
  c_hooks_link(&session->hooks);
  c_session_replacements_report(session);
  session->data = concordia_data_compute(&session->arena, catalog, plan, session);
  *out_session  = session;

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

boolean c_session_package_is_left_out(const ConcordiaSession *session, const char *identifier) {
  uint32 i;

  for (i = 0U; i < c_session_entry_count(session); i++) {
    const CSessionEntry *entry = c_session_entry_get(session, i);

    if (nexus_strings_string_equals(entry->package->identifier, identifier)) {
      return entry->cause != NULL;
    }
  }

  return FALSE;
}

ConcordiaIssues concordia_session_issues_get(const ConcordiaSession *session) {
  ConcordiaIssues issues;

  NEXUS_PROGRAM_PRECONDITION(session != NULL, "concordia_session_issues_get: NULL session");

  issues.items = (const ConcordiaIssue *)nexus_data_list_data_get_const(session->issues);
  issues.count = (uint32)nexus_data_list_length_get(session->issues);

  return issues;
}

PPlugin *concordia_session_plugin_get(const ConcordiaSession *session, const char *identifier) {
  uint32 i;

  NEXUS_PROGRAM_PRECONDITION(session != NULL && identifier != NULL, "concordia_session_plugin_get: NULL argument");

  for (i = 0U; i < c_session_entry_count(session); i++) {
    const CSessionEntry *entry = c_session_entry_get(session, i);

    if (nexus_strings_string_equals(entry->package->identifier, identifier)) {
      return entry->plugin;
    }
  }

  return NULL;
}

NexusError *concordia_session_stop(ConcordiaSession *session) {
  NexusError *error;
  uint32      i;

  NEXUS_PROGRAM_PRECONDITION(session != NULL, "concordia_session_stop: NULL session");

  for (i = c_session_entry_count(session); i > 0U; i--) {
    CSessionEntry *entry = c_session_entry_get(session, i - 1U);

    if (entry->plugin == NULL) {
      continue;
    }

    error = proteus_plugin_loader_plugin_destroy(session->loader, entry->plugin);

    if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
      return error;
    }

    entry->plugin = NULL;
    c_hooks_forget(&session->hooks, i - 1U);
  }

  c_session_interfaces_withdraw(session);

  /* A table still held answers from these, so that it reads nothing released below. */
  session->data        = NULL;
  session->is_starting = FALSE;
  nexus_data_arena_release(&session->arena);

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}
