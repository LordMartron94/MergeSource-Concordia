#include <nexus.h>

#include "../concordia.h"
#include "./c_internal.h"

#define C_ISSUE_OPENING         "Package %s "
#define C_ISSUE_REJECTED        "was rejected"
#define C_ISSUE_UNTRUSTED       "is not trusted"
#define C_ISSUE_DUPLICATE       "was not added a second time"
#define C_ISSUE_MISSING         "requires %s, which is missing"
#define C_ISSUE_ABSENT          "is enabled and missing"
#define C_ISSUE_USES_VERSION    "uses %s at a version it does not accept, so it loads without it"
#define C_ISSUE_USES_IGNORED    "uses %s at a version it does not accept"
#define C_ISSUE_VERSION         "requires another version of %s"
#define C_ISSUE_CYCLE           "is part of a dependency cycle"
#define C_ISSUE_INCOMPATIBLE    "is incompatible with %s"
#define C_ISSUE_EXCLUDED        "was left out because it is incompatible with %s"
#define C_ISSUE_RANGED_NAME     "gives a version range for %s, but a provided name takes none"
#define C_ISSUE_RANGE_WAIVED    ", and the profile overrides that"
#define C_ISSUE_UNCHOSEN        "requires %s, and no provider is chosen among "
#define C_ISSUE_CANDIDATE_FIRST "%s"
#define C_ISSUE_CANDIDATE_NEXT  ", %s"
#define C_ISSUE_FIELD           "sets a field that %s also sets"
#define C_ISSUE_PATCH           "has a patch operation that was skipped"
#define C_ISSUE_HOOK            "replaces a hook point that %s also replaces"
#define C_ISSUE_LEFT_OUT        "was left out because %s was left out"
#define C_ISSUE_ROOT            ", starting with %s"
#define C_ISSUE_LOAD            "failed to load"
#define C_ISSUE_HOOK_REFUSED    "has a hook that was not added, on %s"
#define C_ISSUE_POINT_REFUSED   "has a hook point that was refused, %s"
#define C_ISSUE_FORCED          "is forced to load after %s by the profile"
#define C_ISSUE_INCOMPATIBILITY " (%s)"
#define C_ISSUE_RESOLVER        ", resolved by %s"
#define C_ISSUE_OVERRIDDEN      ", which the profile overrides"
#define C_ISSUE_DETAIL          ": %s"
#define C_ISSUE_END             "."

#define C_ISSUE_OTHER_UNNAMED "another package"

/* Summary: stops on a failure, which a growable builder has none of. */
static void c_issue_append_check(NexusError *error) {
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    NEXUS_PROGRAM_PANIC_ERROR(error);
  }
}

ConcordiaIssue c_issue_create(ConcordiaIssueKind kind, const char *package, const char *other, const char *detail) {
  ConcordiaIssue issue;

  nexus_memory_bytes_clear(&issue, NEXUS_SIZEOF(issue));
  issue.kind    = kind;
  issue.package = package;
  issue.other   = other;
  issue.detail  = detail;

  return issue;
}

const char *concordia_issue_format(NexusDataArena *arena, const ConcordiaIssue *issue) {
  NexusStringBuilder builder;
  const char        *other;
  const char        *sentence;
  uint32             i;
  boolean            is_ranged_name;

  NEXUS_PROGRAM_PRECONDITION(arena != NULL && issue != NULL && issue->package != NULL, "concordia_issue_format: NULL argument");

  is_ranged_name = issue->kind == CIK_WRONG_VERSION && issue->detail != NULL && nexus_strings_string_equals(issue->detail, C_FAULT_NAME_VERSION);

  builder = nexus_strings_string_builder_create_growable(0U);
  other   = issue->other != NULL ? issue->other : C_ISSUE_OTHER_UNNAMED;
  c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, C_ISSUE_OPENING, issue->package));

  switch (issue->kind) {
  case CIK_REJECTED_MANIFEST:
    c_issue_append_check(nexus_strings_string_builder_append(&builder, C_ISSUE_REJECTED));
    break;
  case CIK_UNTRUSTED:
    c_issue_append_check(nexus_strings_string_builder_append(&builder, C_ISSUE_UNTRUSTED));
    break;
  case CIK_DUPLICATE:
    c_issue_append_check(nexus_strings_string_builder_append(&builder, C_ISSUE_DUPLICATE));
    break;
  case CIK_MISSING_REQUIREMENT:
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, C_ISSUE_MISSING, other));
    break;
  case CIK_NOT_INSTALLED:
    c_issue_append_check(nexus_strings_string_builder_append(&builder, C_ISSUE_ABSENT));
    break;
  case CIK_WRONG_VERSION:
    if (is_ranged_name) {
      c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, C_ISSUE_RANGED_NAME, other));
      break;
    }

    sentence = C_ISSUE_VERSION;

    /* Only a use is a warning, and an overridden one does not load without the package. */
    if (issue->is_warning) {
      sentence = issue->is_overridden ? C_ISSUE_USES_IGNORED : C_ISSUE_USES_VERSION;
    }

    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, sentence, other));
    break;
  case CIK_CYCLE:
    c_issue_append_check(nexus_strings_string_builder_append(&builder, C_ISSUE_CYCLE));
    break;
  case CIK_INCOMPATIBLE:
    sentence = issue->is_warning || issue->is_overridden ? C_ISSUE_INCOMPATIBLE : C_ISSUE_EXCLUDED;
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, sentence, other));
    break;
  case CIK_PROVIDER_UNCHOSEN:
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, C_ISSUE_UNCHOSEN, other));

    for (i = 0U; i < issue->candidate_count; i++) {
      c_issue_append_check(
          nexus_strings_string_builder_append_formatted(&builder, i == 0U ? C_ISSUE_CANDIDATE_FIRST : C_ISSUE_CANDIDATE_NEXT, issue->candidates[i]));
    }

    break;
  case CIK_FIELD_SET_TWICE:
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, C_ISSUE_FIELD, other));
    break;
  case CIK_INVALID_PATCH:
    c_issue_append_check(nexus_strings_string_builder_append(&builder, C_ISSUE_PATCH));
    break;
  case CIK_HOOK_REPLACED_TWICE:
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, C_ISSUE_HOOK, other));
    break;
  case CIK_REQUIREMENT_LEFT_OUT:
    if (issue->other == NULL && issue->cause != NULL) {
      other = issue->cause;
    }

    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, C_ISSUE_LEFT_OUT, other));

    if (issue->cause != NULL && !nexus_strings_string_equals(issue->cause, other)) {
      c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, C_ISSUE_ROOT, issue->cause));
    }

    break;
  case CIK_LOAD_FAILED:
    c_issue_append_check(nexus_strings_string_builder_append(&builder, C_ISSUE_LOAD));
    break;
  case CIK_HOOK_REFUSED:
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, C_ISSUE_HOOK_REFUSED, other));
    break;
  case CIK_HOOK_POINT_REFUSED:
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, C_ISSUE_POINT_REFUSED, other));
    break;
  case CIK_FORCED_ORDER:
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, C_ISSUE_FORCED, other));
    break;
  default:
    NEXUS_PROGRAM_PANIC("unknown ConcordiaIssueKind %u", (uint32)issue->kind);
  }

  if (issue->incompatibility != NULL) {
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, C_ISSUE_INCOMPATIBILITY, issue->incompatibility));
  }

  if (issue->resolved_by != NULL) {
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, C_ISSUE_RESOLVER, issue->resolved_by));
  }

  /* A forced order is the profile's own, and its sentence says so. */
  if (issue->is_overridden && issue->kind != CIK_FORCED_ORDER) {
    c_issue_append_check(nexus_strings_string_builder_append(&builder, is_ranged_name ? C_ISSUE_RANGE_WAIVED : C_ISSUE_OVERRIDDEN));
  }

  /* The sentence of a ranged name says its detail itself. */
  if (issue->detail != NULL && !is_ranged_name) {
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, C_ISSUE_DETAIL, issue->detail));
  }

  /* A reason that a manifest wrote may end the sentence itself. */
  if (!nexus_strings_string_ends_with(nexus_strings_string_builder_string_get(&builder), C_ISSUE_END)) {
    c_issue_append_check(nexus_strings_string_builder_append(&builder, C_ISSUE_END));
  }

  sentence = nexus_data_arena_text_copy(arena, nexus_strings_string_builder_string_get(&builder), nexus_strings_string_builder_length_get(&builder));
  nexus_strings_string_builder_destroy(&builder);

  return sentence;
}

boolean concordia_issue_override_get(const ConcordiaIssue *issue, ConcordiaOverride *out_override) {
  NEXUS_PROGRAM_PRECONDITION(issue != NULL && out_override != NULL, "concordia_issue_override_get: NULL argument");

  switch (issue->kind) {
  case CIK_WRONG_VERSION:
    out_override->kind    = COK_IGNORE_VERSION;
    out_override->subject = issue->package;
    out_override->other   = issue->other;

    return issue->other != NULL;
  case CIK_INCOMPATIBLE:
    out_override->kind    = COK_IGNORE_INCOMPATIBILITY;
    out_override->subject = issue->incompatibility;
    out_override->other   = issue->incompatibility_version;

    return issue->incompatibility != NULL;
  case CIK_PROVIDER_UNCHOSEN:
    out_override->kind    = COK_CHOOSE_PROVIDER;
    out_override->subject = issue->other;
    out_override->other   = issue->candidate_count > 0U ? issue->candidates[0] : NULL;

    return out_override->subject != NULL && out_override->other != NULL;
  case CIK_CYCLE:
    /* "other" is what this package requires on the cycle: loaded after it, the requirement no longer orders them. */
    out_override->kind    = COK_ORDER_AFTER;
    out_override->subject = issue->other;
    out_override->other   = issue->package;

    return issue->other != NULL;
  case CIK_REJECTED_MANIFEST:
  case CIK_UNTRUSTED:
  case CIK_DUPLICATE:
  case CIK_MISSING_REQUIREMENT:
  case CIK_FIELD_SET_TWICE:
  case CIK_INVALID_PATCH:
  case CIK_HOOK_REPLACED_TWICE:
  case CIK_REQUIREMENT_LEFT_OUT:
  case CIK_LOAD_FAILED:
  case CIK_HOOK_REFUSED:
  case CIK_HOOK_POINT_REFUSED:
  case CIK_NOT_INSTALLED:
  case CIK_FORCED_ORDER:
    return FALSE;
  default:
    NEXUS_PROGRAM_PANIC("unknown ConcordiaIssueKind %u", (uint32)issue->kind);
  }

  return FALSE;
}
