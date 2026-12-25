#include <nexus.h>
#include <proteus_plugin_api.h>

#if defined(C_PLUGIN_READS) || defined(C_PLUGIN_OWNS) || defined(C_PLUGIN_HOOKS)
#  include "../concordia.h"
#endif
#include "./c_session_interfaces.h"

/*
One source, many builds. C_PLUGIN_IDENTIFIER names the plugin and
C_PLUGIN_BUILD is what its greeting answers. A build with C_PLUGIN_GREETS
provides the greeting, one with C_PLUGIN_ASKS requires it and exports the
probe, one with C_PLUGIN_READS requires concordia.values and exports the
reader, and C_PLUGIN_FAILS and C_PLUGIN_CRASHES say what load does. A build
with C_PLUGIN_OWNS declares the test's hook point and exports the chain, one
with C_PLUGIN_HOOKS hooks that point, replacing it with C_PLUGIN_REPLACES.
*/

__attribute__((constructor)) static void c_plugin_construct(void) {
  c_session_tests_mark();
}

PROTEUS_IMPORT_DEFINE(CTestJournal);

#ifdef C_PLUGIN_GREETS
static int32 c_plugin_build(void *context) {
  (void)context;

  return C_PLUGIN_BUILD;
}

PROTEUS_EXPORT_DEFINE(CTestGreeting) = {NULL, c_plugin_build};
#endif

#ifdef C_PLUGIN_ASKS
PROTEUS_IMPORT_DEFINE(CTestGreeting);

static int32 c_plugin_greeting_build(void *context) {
  (void)context;

  return CTestGreeting_import.build == NULL ? -1 : CTestGreeting_import.build(CTestGreeting_import.context);
}

PROTEUS_EXPORT_DEFINE(CTestProbe) = {NULL, c_plugin_greeting_build};
#endif

static void c_plugin_note(const char *event) {
  CTestJournal_import.note(CTestJournal_import.context, event);
}

#ifdef C_PLUGIN_READS
PROTEUS_IMPORT_DEFINE(ConcordiaValues);

/* Summary: reports one value as concordia.values gives it: the text of the number, or "none". */
static void c_plugin_report(void *context, const char *type, const char *record, const char *field) {
  const NexusJson *value = ConcordiaValues_field_get(&ConcordiaValues_import, type, record, field);

  (void)context;
  c_plugin_note(value == NULL ? "none " : value->text);
}

PROTEUS_EXPORT_DEFINE(CTestReader) = {NULL, c_plugin_report};
#endif

#if defined(C_PLUGIN_OWNS) || defined(C_PLUGIN_HOOKS)
PROTEUS_IMPORT_DEFINE(ConcordiaHooks);
#endif

#ifdef C_PLUGIN_OWNS
static int32 c_plugin_original(int32 value) {
  return value * C_PLUGIN_BUILD;
}

static int32 c_plugin_damage(void *context) {
  CTestDamage *head = (CTestDamage *)ConcordiaHooks_point_get(&ConcordiaHooks_import, C_TEST_POINT);

  (void)context;

  return head == NULL ? -1 : head(1);
}

static boolean c_plugin_hook_late(void *context) {
  static ConcordiaFunction *next = NULL;

  (void)context;

  return ConcordiaHooks_hook_add(&ConcordiaHooks_import, C_TEST_POINT, (ConcordiaFunction *)c_plugin_original, &next);
}

static void c_plugin_declare_late(void *context) {
  (void)context;
  ConcordiaHooks_point_declare(&ConcordiaHooks_import, C_TEST_LATE_POINT, (ConcordiaFunction *)c_plugin_original);
}

PROTEUS_EXPORT_DEFINE(CTestChain) = {NULL, c_plugin_damage, c_plugin_hook_late, c_plugin_declare_late};
#endif

#ifdef C_PLUGIN_PROXIES
PROTEUS_IMPORT_DEFINE(CTestChain);
#endif

#ifdef C_PLUGIN_HOOKS
static ConcordiaFunction *c_plugin_next = NULL;

/* Summary: appends this build's digit to what the next link answers, or answers it alone in the next link's place. */
static int32 c_plugin_hook(int32 value) {
#  ifdef C_PLUGIN_REPLACES
  (void)value;

  return C_PLUGIN_BUILD;
#  else
  CTestDamage *next = (CTestDamage *)c_plugin_next;

  return next == NULL ? -1 : (next(value) * 10) + C_PLUGIN_BUILD;
#  endif
}
#endif

static NexusError *c_plugin_load(const ProteusState *state, void **out_user_data) {
  (void)state;
  *out_user_data = NULL;
  c_plugin_note(C_PLUGIN_IDENTIFIER "+ ");

#ifdef C_PLUGIN_READS
  c_plugin_report(NULL, "weapon", "sword", "damage");
#endif

#ifdef C_PLUGIN_OWNS
  ConcordiaHooks_point_declare(&ConcordiaHooks_import, C_TEST_POINT, (ConcordiaFunction *)c_plugin_original);
  c_plugin_note(ConcordiaHooks_point_get(&ConcordiaHooks_import, C_TEST_POINT) == NULL ? "unready " : "ready ");
#endif

#ifdef C_PLUGIN_HOOKS
  c_plugin_note(ConcordiaHooks_hook_add(&ConcordiaHooks_import, C_TEST_POINT, (ConcordiaFunction *)c_plugin_hook, &c_plugin_next) ? "yes " : "no ");
#endif

#ifdef C_PLUGIN_PROXIES
  /* The owner's functions register for it, while this plugin is the one that starts. */
  c_plugin_note(CTestChain_hook_late(&CTestChain_import) ? "yes " : "no ");
  CTestChain_declare_late(&CTestChain_import);
#endif

#ifdef C_PLUGIN_CRASHES
  NEXUS_PROGRAM_PANIC("this plugin dies while it starts");
#endif

#ifdef C_PLUGIN_FAILS
  return PROTEUS_PLUGIN_FAILURE("cannot start");
#else
  return NEXUS_PROGRAM_ERROR_SUCCESS();
#endif
}

static NexusError *c_plugin_unload(void *user_data) {
#ifdef C_PLUGIN_STICKS
  static boolean has_refused = FALSE;
#endif

  (void)user_data;

#ifdef C_PLUGIN_STICKS
  if (!has_refused) {
    has_refused = TRUE;

    return PROTEUS_PLUGIN_FAILURE("cannot stop yet");
  }
#endif

#ifdef C_PLUGIN_OWNS
  /* The plugins that hooked have been unloaded, so the chain is the original again. */
  c_plugin_note(c_plugin_damage(NULL) == C_PLUGIN_BUILD ? "original " : "hooked ");
#endif

  c_plugin_note(C_PLUGIN_IDENTIFIER "- ");

  return NEXUS_PROGRAM_ERROR_SUCCESS();
}

static const ProteusPluginLifecycle c_plugin_lifecycle = {c_plugin_load, c_plugin_unload, NULL, NULL};

#define C_PLUGIN_COMPATIBLE PROTEUS_VERSION_COMPATIBLE(PROTEUS_VERSION(1, 0, 0))

#if defined(C_PLUGIN_OWNS) || defined(C_PLUGIN_HOOKS)
#  define C_PLUGIN_REQUIRES(R) R(CTestJournal, PROTEUS_REQUIRED, C_PLUGIN_COMPATIBLE) R(ConcordiaHooks, PROTEUS_REQUIRED, C_PLUGIN_COMPATIBLE)
#elif defined(C_PLUGIN_READS)
#  define C_PLUGIN_REQUIRES(R) R(CTestJournal, PROTEUS_REQUIRED, C_PLUGIN_COMPATIBLE) R(ConcordiaValues, PROTEUS_REQUIRED, C_PLUGIN_COMPATIBLE)
#elif defined(C_PLUGIN_PROXIES)
#  define C_PLUGIN_REQUIRES(R) R(CTestJournal, PROTEUS_REQUIRED, C_PLUGIN_COMPATIBLE) R(CTestChain, PROTEUS_REQUIRED, C_PLUGIN_COMPATIBLE)
#elif defined(C_PLUGIN_ASKS)
#  define C_PLUGIN_REQUIRES(R) R(CTestJournal, PROTEUS_REQUIRED, C_PLUGIN_COMPATIBLE) R(CTestGreeting, PROTEUS_REQUIRED, C_PLUGIN_COMPATIBLE)
#else
#  define C_PLUGIN_REQUIRES(R) R(CTestJournal, PROTEUS_REQUIRED, C_PLUGIN_COMPATIBLE)
#endif

#ifdef C_PLUGIN_GREETS
#  define C_PLUGIN_PROVIDES(P) P(CTestGreeting)
#elif defined(C_PLUGIN_ASKS)
#  define C_PLUGIN_PROVIDES(P) P(CTestProbe)
#elif defined(C_PLUGIN_READS)
#  define C_PLUGIN_PROVIDES(P) P(CTestReader)
#elif defined(C_PLUGIN_OWNS)
#  define C_PLUGIN_PROVIDES(P) P(CTestChain)
#else
#  define C_PLUGIN_PROVIDES(P)
#endif

PROTEUS_PLUGIN_DEFINE(C_PLUGIN_IDENTIFIER, C_PLUGIN_IDENTIFIER, PROTEUS_VERSION(1, 0, 0), C_PLUGIN_REQUIRES, C_PLUGIN_PROVIDES, c_plugin_lifecycle);
