#include <nexus.h>

#include "../concordia.h"
#include "./c_test.h"

typedef struct CTestSentence {
  ConcordiaIssue issue;
  const char    *sentence;
} CTestSentence;

/*
Fields in order: kind, is_warning, is_overridden, package, other, candidates,
candidate_count, incompatibility, incompatibility_version, resolved_by, detail,
cause.
*/
static const char *const c_test_candidates[] = {"one", "two", "three"};

static const CTestSentence c_test_sentences[] = {
    {{CIK_REJECTED_MANIFEST, FALSE, FALSE, "a", NULL, NULL, 0U, NULL, NULL, NULL, "\"x\" is missing", NULL},
     "Package a was rejected: \"x\" is missing."},
    {{CIK_UNTRUSTED, FALSE, FALSE, "a", NULL, NULL, 0U, NULL, NULL, NULL, "it is not signed", NULL}, "Package a is not trusted: it is not signed."},
    {{CIK_DUPLICATE, FALSE, FALSE, "a", NULL, NULL, 0U, NULL, NULL, NULL, "version 1.0.0 is there twice", NULL},
     "Package a was not added a second time: version 1.0.0 is there twice."},
    {{CIK_MISSING_REQUIREMENT, FALSE, FALSE, "a", "b", NULL, 0U, NULL, NULL, NULL, "^1.0.0", NULL},
     "Package a requires b, which is missing: ^1.0.0."},
    {{CIK_NOT_INSTALLED, FALSE, FALSE, "a", NULL, NULL, 0U, NULL, NULL, NULL, "it is not installed", NULL},
     "Package a is enabled and missing: it is not installed."},
    {{CIK_WRONG_VERSION, FALSE, FALSE, "a", "b", NULL, 0U, NULL, NULL, NULL, "^1.0.0", NULL}, "Package a requires another version of b: ^1.0.0."},
    {{CIK_WRONG_VERSION, TRUE, FALSE, "a", "b", NULL, 0U, NULL, NULL, NULL, "^1.0.0", NULL},
     "Package a uses b at a version it does not accept, so it loads without it: ^1.0.0."},
    {{CIK_WRONG_VERSION, FALSE, TRUE, "a", "b", NULL, 0U, NULL, NULL, NULL, "^1.0.0", NULL},
     "Package a requires another version of b, which the profile overrides: ^1.0.0."},
    {{CIK_CYCLE, FALSE, FALSE, "a", NULL, NULL, 0U, NULL, NULL, NULL, "a, b, a", NULL}, "Package a is part of a dependency cycle: a, b, a."},
    {{CIK_INCOMPATIBLE, FALSE, FALSE, "a", "b", NULL, 0U, "a.clash", NULL, NULL, "both draw the sky", NULL},
     "Package a was left out because it is incompatible with b (a.clash): both draw the sky."},
    {{CIK_INCOMPATIBLE, TRUE, FALSE, "a", "b", NULL, 0U, "a.clash", "1.0.0", NULL, "Both draw the sky.", NULL},
     "Package a is incompatible with b (a.clash): Both draw the sky."},
    {{CIK_WRONG_VERSION, FALSE, FALSE, "a", "ui", NULL, 0U, NULL, NULL, NULL, "a provided name takes no version range", NULL},
     "Package a gives a version range for ui, but a provided name takes none."},
    {{CIK_WRONG_VERSION, TRUE, TRUE, "a", "ui", NULL, 0U, NULL, NULL, NULL, "a provided name takes no version range", NULL},
     "Package a gives a version range for ui, but a provided name takes none, and the profile overrides that."},
    {{CIK_INCOMPATIBLE, TRUE, TRUE, "a", "b", NULL, 0U, "a.clash", NULL, "c", NULL, NULL},
     "Package a is incompatible with b (a.clash), resolved by c, which the profile overrides."},
    {{CIK_INCOMPATIBLE, FALSE, FALSE, "a", NULL, NULL, 0U, NULL, NULL, NULL, NULL, NULL},
     "Package a was left out because it is incompatible with another package."},
    {{CIK_PROVIDER_UNCHOSEN, FALSE, FALSE, "a", "ui", c_test_candidates, 3U, NULL, NULL, NULL, NULL, NULL},
     "Package a requires ui, and no provider is chosen among one, two, three."},
    {{CIK_FIELD_SET_TWICE, TRUE, FALSE, "b", "a", NULL, 0U, NULL, NULL, NULL, "weapon sword damage", NULL},
     "Package b sets a field that a also sets: weapon sword damage."},
    {{CIK_INVALID_PATCH, TRUE, FALSE, "a", NULL, NULL, 0U, NULL, NULL, NULL, "operation 3 of p.json", NULL},
     "Package a has a patch operation that was skipped: operation 3 of p.json."},
    {{CIK_HOOK_REPLACED_TWICE, TRUE, FALSE, "b", "a", NULL, 0U, NULL, NULL, NULL, "combat.damage", NULL},
     "Package b replaces a hook point that a also replaces: combat.damage."},
    {{CIK_REQUIREMENT_LEFT_OUT, FALSE, FALSE, "a", "b", NULL, 0U, NULL, NULL, NULL, NULL, "c"},
     "Package a was left out because b was left out, starting with c."},
    {{CIK_REQUIREMENT_LEFT_OUT, FALSE, FALSE, "a", "b", NULL, 0U, NULL, NULL, NULL, NULL, "b"}, "Package a was left out because b was left out."},
    {{CIK_REQUIREMENT_LEFT_OUT, FALSE, FALSE, "a", NULL, NULL, 0U, NULL, NULL, NULL, NULL, "c"}, "Package a was left out because c was left out."},
    {{CIK_LOAD_FAILED, FALSE, FALSE, "a", NULL, NULL, 0U, NULL, NULL, NULL, "it refused to start", NULL},
     "Package a failed to load: it refused to start."},
    {{CIK_HOOK_REFUSED, TRUE, FALSE, "a", "combat.damage", NULL, 0U, NULL, NULL, NULL, "no such point is declared", NULL},
     "Package a has a hook that was not added, on combat.damage: no such point is declared."},
    {{CIK_FORCED_ORDER, TRUE, TRUE, "a", "b", NULL, 0U, NULL, NULL, NULL, NULL, NULL}, "Package a is forced to load after b by the profile."}};

/* Summary: nothing silences a trust, manifest, load or interface problem, or one that no override addresses. */
static void c_test_unsilenced(void) {
  static const ConcordiaIssueKind kinds[] = {CIK_REJECTED_MANIFEST, CIK_UNTRUSTED,     CIK_DUPLICATE,           CIK_MISSING_REQUIREMENT,
                                             CIK_FIELD_SET_TWICE,   CIK_INVALID_PATCH, CIK_HOOK_REPLACED_TWICE, CIK_REQUIREMENT_LEFT_OUT,
                                             CIK_LOAD_FAILED,       CIK_HOOK_REFUSED,  CIK_NOT_INSTALLED,       CIK_FORCED_ORDER};
  ConcordiaOverride               override;
  ConcordiaIssue                  issue;
  uint32                          i;

  for (i = 0U; i < (uint32)(NEXUS_SIZEOF(kinds) / NEXUS_SIZEOF(kinds[0])); i++) {
    nexus_memory_bytes_clear(&issue, NEXUS_SIZEOF(issue));
    issue.kind            = kinds[i];
    issue.package         = "a";
    issue.other           = "b";
    issue.candidates      = c_test_candidates;
    issue.candidate_count = 3U;
    issue.incompatibility = "x";
    C_TEST_REQUIRE(!concordia_issue_override_get(&issue, &override));
  }
}

/* Summary: the override for an incompatibility names the version of it that was broken. */
static void c_test_versioned(void) {
  ConcordiaOverride override;
  ConcordiaIssue    issue;

  nexus_memory_bytes_clear(&issue, NEXUS_SIZEOF(issue));
  issue.kind                    = CIK_INCOMPATIBLE;
  issue.package                 = "a";
  issue.incompatibility         = "x";
  issue.incompatibility_version = "1.2.0";
  C_TEST_REQUIRE(concordia_issue_override_get(&issue, &override) && override.other != NULL && nexus_strings_string_equals(override.other, "1.2.0"));
}

typedef struct CTestChange {
  ConcordiaChange change;
  const char     *sentence;
} CTestChange;

/* Fields in order: kind, override_kind, subject, from, to. */
static const CTestChange c_test_changes[] = {
    {{CCK_ENABLE, COK_IGNORE_INCOMPATIBILITY, "a", NULL, "1.2.0"}, "Enable package a at version 1.2.0."},
    {{CCK_ENABLE, COK_IGNORE_INCOMPATIBILITY, "a", NULL, NULL}, "Enable package a."},
    {{CCK_DISABLE, COK_IGNORE_INCOMPATIBILITY, "a", "1.2.0", NULL}, "Disable package a."},
    {{CCK_VERSION, COK_IGNORE_INCOMPATIBILITY, "a", "1.2.0", "2.0.0"}, "Change package a from version 1.2.0 to 2.0.0."},
    {{CCK_PROVIDER, COK_IGNORE_INCOMPATIBILITY, "ui", NULL, "b"}, "Choose package b to provide ui."},
    {{CCK_PROVIDER, COK_IGNORE_INCOMPATIBILITY, "ui", "a", "b"}, "Choose package b instead of a to provide ui."},
    {{CCK_OVERRIDE, COK_IGNORE_INCOMPATIBILITY, "a.clash", NULL, NULL}, "Ignore incompatibility a.clash."},
    {{CCK_OVERRIDE, COK_IGNORE_INCOMPATIBILITY, "a.clash", NULL, "1.0.0"}, "Ignore incompatibility a.clash at version 1.0.0."},
    {{CCK_OVERRIDE, COK_IGNORE_VERSION, "a", NULL, "b"}, "Let package a accept the version of b that is there."},
    {{CCK_OVERRIDE, COK_IGNORE_RESOLVER, "a", NULL, NULL}, "Switch off what package a resolves."},
    {{CCK_OVERRIDE, COK_CHOOSE_PROVIDER, "ui", NULL, "b"}, "Choose package b to provide ui."},
    {{CCK_OVERRIDE, COK_ORDER_AFTER, "a", NULL, "b"}, "Load package a after b."}};

/* Summary: every kind of change and of override has its sentence. */
static void c_test_change_sentences(NexusDataArena *arena) {
  boolean     is_covered[CCK_OVERRIDE + 1]             = {FALSE};
  boolean     is_override_covered[COK_ORDER_AFTER + 1] = {FALSE};
  const char *sentence;
  uint32      i;

  for (i = 0U; i < NEXUS_SIZEOF(c_test_changes) / NEXUS_SIZEOF(c_test_changes[0]); i++) {
    const ConcordiaChange *change = &c_test_changes[i].change;

    sentence                 = concordia_change_format(arena, change);
    is_covered[change->kind] = TRUE;

    if (change->kind == CCK_OVERRIDE) {
      is_override_covered[change->override_kind] = TRUE;
    }

    if (!nexus_strings_string_equals(sentence, c_test_changes[i].sentence)) {
      c_test_failure_report(__FILE__, __LINE__, sentence);
    }
  }

  for (i = 0U; i <= (uint32)CCK_OVERRIDE; i++) {
    C_TEST_REQUIRE(is_covered[i]);
  }

  for (i = 0U; i <= (uint32)COK_ORDER_AFTER; i++) {
    C_TEST_REQUIRE(is_override_covered[i]);
  }
}

int main(void) {
  NexusDataArena arena;
  const char    *sentence;
  boolean        is_covered[CIK_FORCED_ORDER + 1] = {FALSE};
  uint32         i;

  nexus_data_arena_initialize(&arena);

  for (i = 0U; i < NEXUS_SIZEOF(c_test_sentences) / NEXUS_SIZEOF(c_test_sentences[0]); i++) {
    sentence                                   = concordia_issue_format(&arena, &c_test_sentences[i].issue);
    is_covered[c_test_sentences[i].issue.kind] = TRUE;

    if (!nexus_strings_string_equals(sentence, c_test_sentences[i].sentence)) {
      c_test_failure_report(__FILE__, __LINE__, sentence);
    }
  }

  /* A refused hook point is the session tests'. */
  for (i = 0U; i <= (uint32)CIK_FORCED_ORDER; i++) {
    C_TEST_REQUIRE(is_covered[i] || i == (uint32)CIK_HOOK_POINT_REFUSED);
  }

  c_test_unsilenced();
  c_test_versioned();
  c_test_change_sentences(&arena);
  nexus_data_arena_release(&arena);

  return c_test_failures == 0 ? 0 : 1;
}
