#include <nexus.h>

#include "../concordia.h"
#include "./c_internal.h"

/* Ends a sentence that does not end itself. */
#define C_ISSUE_END "."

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
  other   = issue->other != NULL ? issue->other : "another package";
  c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, "Package %s ", issue->package));

  switch (issue->kind) {
  case CIK_REJECTED_MANIFEST:
    c_issue_append_check(nexus_strings_string_builder_append(&builder, "was rejected"));
    break;
  case CIK_UNTRUSTED:
    c_issue_append_check(nexus_strings_string_builder_append(&builder, "is not trusted"));
    break;
  case CIK_DUPLICATE:
    c_issue_append_check(nexus_strings_string_builder_append(&builder, "was not added a second time"));
    break;
  case CIK_MISSING_REQUIREMENT:
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, "requires %s, which is missing", other));
    break;
  case CIK_NOT_INSTALLED:
    c_issue_append_check(nexus_strings_string_builder_append(&builder, "is enabled and missing"));
    break;
  case CIK_WRONG_VERSION:
    if (is_ranged_name) {
      c_issue_append_check(
          nexus_strings_string_builder_append_formatted(&builder, "gives a version range for %s, but a provided name takes none", other));
      break;
    }

    sentence = "requires another version of %s";

    /* Only a use is a warning, and an overridden one does not load without the package. */
    if (issue->is_warning) {
      sentence = issue->is_overridden ? "uses %s at a version it does not accept" : "uses %s at a version it does not accept, so it loads without it";
    }

    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, sentence, other));
    break;
  case CIK_CYCLE:
    c_issue_append_check(nexus_strings_string_builder_append(&builder, "is part of a dependency cycle"));
    break;
  case CIK_INCOMPATIBLE:
    sentence = issue->is_warning || issue->is_overridden ? "is incompatible with %s" : "was left out because it is incompatible with %s";
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, sentence, other));
    break;
  case CIK_PROVIDER_UNCHOSEN:
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, "requires %s, and no provider is chosen among ", other));

    for (i = 0U; i < issue->candidate_count; i++) {
      c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, i == 0U ? "%s" : ", %s", issue->candidates[i]));
    }

    break;
  case CIK_FIELD_SET_TWICE:
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, "sets a field that %s also sets", other));
    break;
  case CIK_INVALID_PATCH:
    c_issue_append_check(nexus_strings_string_builder_append(&builder, "has a patch operation that was skipped"));
    break;
  case CIK_HOOK_REPLACED_TWICE:
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, "replaces a hook point that %s also replaces", other));
    break;
  case CIK_REQUIREMENT_LEFT_OUT:
    if (issue->other == NULL && issue->cause != NULL) {
      other = issue->cause;
    }

    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, "was left out because %s was left out", other));

    if (issue->cause != NULL && !nexus_strings_string_equals(issue->cause, other)) {
      c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, ", starting with %s", issue->cause));
    }

    break;
  case CIK_LOAD_FAILED:
    c_issue_append_check(nexus_strings_string_builder_append(&builder, "failed to load"));
    break;
  case CIK_HOOK_REFUSED:
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, "has a hook that was not added, on %s", other));
    break;
  case CIK_HOOK_POINT_REFUSED:
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, "has a hook point that was refused, %s", other));
    break;
  case CIK_FORCED_ORDER:
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, "is forced to load after %s by the profile", other));
    break;
  default:
    NEXUS_PROGRAM_PANIC("unknown ConcordiaIssueKind %u", (uint32)issue->kind);
  }

  if (issue->incompatibility != NULL) {
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, " (%s)", issue->incompatibility));
  }

  if (issue->resolved_by != NULL) {
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, ", resolved by %s", issue->resolved_by));
  }

  /* A forced order is the profile's own, and its sentence says so. */
  if (issue->is_overridden && issue->kind != CIK_FORCED_ORDER) {
    c_issue_append_check(
        nexus_strings_string_builder_append(&builder, is_ranged_name ? ", and the profile overrides that" : ", which the profile overrides"));
  }

  /* The sentence of a ranged name says its detail itself. */
  if (issue->detail != NULL && !is_ranged_name) {
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, ": %s", issue->detail));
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
