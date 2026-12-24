#include <nexus.h>

#include "../concordia.h"
#include "./c_internal.h"

#define C_ISSUE_OTHER_UNNAMED "another package"

/* Summary: stops on a failure, which a growable builder has none of. */
static void c_issue_append_check(NexusError *error) {
  if (error->code != GLOBAL_NEXUS_ERROR_SUCCESS) {
    NEXUS_PROGRAM_PANIC_ERROR(error);
  }
}

const char *concordia_issue_format(NexusDataArena *arena, const ConcordiaIssue *issue) {
  NexusStringBuilder builder;
  const char        *other;
  const char        *sentence;
  uint32             i;

  NEXUS_PROGRAM_PRECONDITION(arena != NULL && issue != NULL && issue->package != NULL, "concordia_issue_format: NULL argument");

  builder = nexus_strings_string_builder_create_growable(0U);
  other   = issue->other != NULL ? issue->other : C_ISSUE_OTHER_UNNAMED;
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
  case CIK_WRONG_VERSION:
    c_issue_append_check(nexus_strings_string_builder_append_formatted(
        &builder, issue->is_warning ? "uses %s at a version it does not accept, so it loads without it" : "requires another version of %s", other));
    break;
  case CIK_CYCLE:
    c_issue_append_check(nexus_strings_string_builder_append(&builder, "is part of a dependency cycle"));
    break;
  case CIK_INCOMPATIBLE:
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, "is incompatible with %s", other));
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
  default:
    NEXUS_PROGRAM_PANIC("unknown ConcordiaIssueKind %u", (uint32)issue->kind);
  }

  if (issue->incompatibility != NULL) {
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, " (%s)", issue->incompatibility));
  }

  if (issue->resolved_by != NULL) {
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, ", resolved by %s", issue->resolved_by));
  }

  if (issue->is_overridden) {
    c_issue_append_check(nexus_strings_string_builder_append(&builder, ", which the profile overrides"));
  }

  if (issue->detail != NULL) {
    c_issue_append_check(nexus_strings_string_builder_append_formatted(&builder, ": %s", issue->detail));
  }

  c_issue_append_check(nexus_strings_string_builder_append(&builder, "."));
  sentence = nexus_data_arena_text_copy(arena, nexus_strings_string_builder_string_get(&builder), nexus_strings_string_builder_length_get(&builder));
  nexus_strings_string_builder_destroy(&builder);

  return sentence;
}
