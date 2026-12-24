#include <nexus.h>
#include <ordo.h>

#include "../concordia.h"
#include "./c_internal.h"

/*
One installed package is one item. The items are numbered by identifier, newest
version first, which is how Ordo breaks ties. The identifier comes first, for
c_path_compare.
*/
typedef struct CProposalItem {
  const char             *identifier;
  const ConcordiaPackage *package;
} CProposalItem;

typedef struct CProposalSet {
  uint32 *items;
  uint32  count;
  uint32  capacity;
} CProposalSet;

/* What a constraint means in package terms, for the conflict that names it. */
typedef struct CProposalReason {
  const ConcordiaIssue *issues;
  uint32                count;
} CProposalReason;

typedef struct CProposal {
  NexusDataArena         *arena;
  NexusDataArena         *scratch;
  const ConcordiaCatalog *catalog;
  const ConcordiaProfile *profile;

  CProposalItem *items;
  uint32         item_count;

  ConcordiaReference *wanted; /* what the profile enables, once each, in its order */
  uint32              wanted_count;

  OrdoConstraint  *constraints;
  uint32           constraint_count;
  uint32           constraint_capacity;
  CProposalReason *reasons; /* one per constraint */
  uint32           reason_count;
  uint32           reason_capacity;

  OrdoWish *wishes;
  uint32    wish_count;
  uint32    wish_capacity;

  ConcordiaChange *changes;
  uint32           change_count;
  uint32           change_capacity;

  ConcordiaIssue *issues;
  uint32          issue_count;
  uint32          issue_capacity;
} CProposal;

static const char *c_proposal_version_get(const ConcordiaPackage *package) {
  return nexus_json_member_text_get(package->manifest, C_MEMBER_VERSION);
}

static void c_proposal_set_add(CProposal *proposal, CProposalSet *set, uint32 item) {
  c_list_append(proposal->scratch, (void **)&set->items, &set->count, &set->capacity, &item, NEXUS_SIZEOF(item));
}

/* Summary: the newest item of identifier, or the item count. The others of that identifier follow it. */
static uint32 c_proposal_item_find(const CProposal *proposal, const char *identifier) {
  uint32 i;

  for (i = 0U; i < proposal->item_count; i++) {
    if (nexus_strings_string_equals(proposal->items[i].identifier, identifier)) {
      break;
    }
  }

  return i;
}

/* Summary: TRUE when item is one of identifier's. */
static boolean c_proposal_item_check(const CProposal *proposal, uint32 item, const char *identifier) {
  return item < proposal->item_count && nexus_strings_string_equals(proposal->items[item].identifier, identifier);
}

/* Summary: by identifier, then the newest version first. */
static int32 c_proposal_item_compare(const void *left, const void *right, void *user_data) {
  const CProposalItem *first  = (const CProposalItem *)left;
  const CProposalItem *second = (const CProposalItem *)right;
  int32                order;

  order = c_path_compare(left, right, user_data);

  if (order == 0 && first->package->version != second->package->version) {
    order = first->package->version > second->package->version ? -1 : 1;
  }

  return order;
}

static void c_proposal_items_collect(CProposal *proposal) {
  NexusDataArray view;
  uint32         i;

  proposal->item_count = concordia_catalog_package_count(proposal->catalog);
  proposal->items =
      (CProposalItem *)nexus_data_arena_allocate(proposal->scratch, (uint_large)proposal->item_count * NEXUS_SIZEOF(*proposal->items));

  for (i = 0U; i < proposal->item_count; i++) {
    proposal->items[i].package    = concordia_catalog_package_get(proposal->catalog, i);
    proposal->items[i].identifier = proposal->items[i].package->identifier;
  }

  if (proposal->item_count > 1U) {
    view = nexus_data_array_view_create(proposal->items, NEXUS_SIZEOF(proposal->items[0]), proposal->item_count);
    nexus_data_array_sort(&view, c_proposal_item_compare, NULL);
  }
}

/* Summary: the profile's references; of two to one identifier the first holds, as in a plan. */
static void c_proposal_wanted_collect(CProposal *proposal) {
  uint32 i;
  uint32 at;

  proposal->wanted = (ConcordiaReference *)nexus_data_arena_allocate(
      proposal->scratch, (uint_large)proposal->profile->enabled_count * NEXUS_SIZEOF(*proposal->wanted));

  for (i = 0U; i < proposal->profile->enabled_count; i++) {
    for (at = 0U; at < proposal->wanted_count; at++) {
      if (nexus_strings_string_equals(proposal->wanted[at].identifier, proposal->profile->enabled[i].identifier)) {
        break;
      }
    }

    if (at == proposal->wanted_count) {
      proposal->wanted[proposal->wanted_count++] = proposal->profile->enabled[i];
    }
  }
}

/* Summary: an issue of one package, in the arena; other and detail may be NULL. */
static CProposalReason c_proposal_reason_create(const CProposal *proposal, ConcordiaIssueKind kind, const char *package, const char *other,
                                                const char *detail) {
  CProposalReason reason;
  ConcordiaIssue *issue;

  issue = (ConcordiaIssue *)nexus_data_arena_allocate(proposal->arena, NEXUS_SIZEOF(*issue));
  nexus_memory_bytes_clear(issue, NEXUS_SIZEOF(*issue));
  issue->kind    = kind;
  issue->package = package;
  issue->other   = other;
  issue->detail  = detail;
  reason.issues  = issue;
  reason.count   = 1U;

  return reason;
}

/*
Summary: adds "if every set of when has a chosen item, one of any is chosen" and
  gives its number. The sets are copied.
*/
static uint32 c_proposal_constraint_add(CProposal *proposal, const OrdoItems *when, uint32 when_count, const CProposalSet *any,
                                        CProposalReason reason) {
  OrdoConstraint constraint;
  OrdoItems     *sets;

  sets = (OrdoItems *)nexus_data_arena_allocate(proposal->scratch, (uint_large)when_count * NEXUS_SIZEOF(*sets));

  if (when_count > 0U) {
    nexus_memory_bytes_copy(when, sets, (uint_large)when_count * NEXUS_SIZEOF(*sets));
  }

  constraint.kind       = OCK_IMPLIES;
  constraint.when       = sets;
  constraint.when_count = when_count;
  constraint.any.items  = any->items;
  constraint.any.count  = any->count;
  c_list_append(proposal->scratch, (void **)&proposal->constraints, &proposal->constraint_count, &proposal->constraint_capacity, &constraint,
                NEXUS_SIZEOF(constraint));
  c_list_append(proposal->scratch, (void **)&proposal->reasons, &proposal->reason_count, &proposal->reason_capacity, &reason, NEXUS_SIZEOF(reason));

  return proposal->constraint_count - 1U;
}

/* Summary: a set of one item, as a constraint's "when" holds it. */
static OrdoItems c_proposal_one(const CProposal *proposal, uint32 item) {
  OrdoItems one;
  uint32   *items;

  items     = (uint32 *)nexus_data_arena_allocate(proposal->scratch, NEXUS_SIZEOF(*items));
  *items    = item;
  one.items = items;
  one.count = 1U;

  return one;
}

static void c_proposal_wish_add(CProposal *proposal, OrdoWishKind kind, uint32 index) {
  OrdoWish wish;

  wish.kind  = kind;
  wish.index = index;
  c_list_append(proposal->scratch, (void **)&proposal->wishes, &proposal->wish_count, &proposal->wish_capacity, &wish, NEXUS_SIZEOF(wish));
}

/* Summary: at most one version of an identifier. */
static void c_proposal_versions_limit(CProposal *proposal) {
  uint32 first;
  uint32 i;

  for (first = 0U; first < proposal->item_count; first = i) {
    CProposalSet    versions;
    CProposalReason reason;
    OrdoConstraint  constraint;

    nexus_memory_bytes_clear(&versions, NEXUS_SIZEOF(versions));
    nexus_memory_bytes_clear(&reason, NEXUS_SIZEOF(reason));

    for (i = first; c_proposal_item_check(proposal, i, proposal->items[first].identifier); i++) {
      c_proposal_set_add(proposal, &versions, i);
    }

    if (versions.count < 2U) {
      continue;
    }

    (void)c_proposal_constraint_add(proposal, NULL, 0U, &versions, reason);
    constraint      = proposal->constraints[proposal->constraint_count - 1U];
    constraint.kind = OCK_AT_MOST_ONE;
    proposal->constraints[proposal->constraint_count - 1U] = constraint;
  }
}

/* Summary: each enabled identifier stays enabled, at some version. */
static void c_proposal_wanted_require(CProposal *proposal) {
  uint32 i;
  uint32 at;

  for (i = 0U; i < proposal->wanted_count; i++) {
    const char     *identifier = proposal->wanted[i].identifier;
    CProposalSet    versions;
    CProposalReason reason;

    nexus_memory_bytes_clear(&versions, NEXUS_SIZEOF(versions));
    nexus_memory_bytes_clear(&reason, NEXUS_SIZEOF(reason));

    for (at = c_proposal_item_find(proposal, identifier); c_proposal_item_check(proposal, at, identifier); at++) {
      c_proposal_set_add(proposal, &versions, at);
    }

    if (versions.count == 0U) {
      reason = c_proposal_reason_create(proposal, CIK_MISSING_REQUIREMENT, identifier, NULL, C_FAULT_NOT_INSTALLED);
    }

    (void)c_proposal_constraint_add(proposal, NULL, 0U, &versions, reason);
  }
}

/* Summary: what one entry of an item's "requires" asks. */
static void c_proposal_requirement_add(CProposal *proposal, uint32 item, const NexusJson *entry) {
  const char     *named   = nexus_json_member_text_get(entry, C_MEMBER_ID);
  const char     *range   = nexus_json_member_text_get(entry, C_MEMBER_VERSION);
  const char     *package = proposal->items[item].identifier;
  OrdoItems       when    = c_proposal_one(proposal, item);
  CProposalSet    any;
  CProposalReason reason;
  uint32          first;
  uint32          i;

  nexus_memory_bytes_clear(&any, NEXUS_SIZEOF(any));
  first = c_proposal_item_find(proposal, named);

  for (i = first; c_proposal_item_check(proposal, i, named); i++) {
    boolean holds = TRUE;

    /* The range was checked with the manifest, so it parses. */
    if (range != NULL && !c_version_range_parse(range, proposal->items[i].package->version, &holds)) {
      NEXUS_PROGRAM_PANIC("the version range \"%s\" of a verified manifest does not parse", range);
    }

    if (holds) {
      c_proposal_set_add(proposal, &any, i);
    }
  }

  reason = c_proposal_reason_create(proposal, first < proposal->item_count ? CIK_WRONG_VERSION : CIK_MISSING_REQUIREMENT, package, named, range);
  (void)c_proposal_constraint_add(proposal, &when, 1U, &any, reason);
}

static void c_proposal_requirements_add(CProposal *proposal) {
  const NexusJson *entries;
  uint32           i;
  uint32           at;

  for (i = 0U; i < proposal->item_count; i++) {
    entries = nexus_json_member_get(proposal->items[i].package->manifest, C_MEMBER_REQUIRES);

    for (at = 0U; entries != NULL && at < entries->count; at++) {
      c_proposal_requirement_add(proposal, i, entries->items[at]);
    }
  }
}

/* Summary: the ranked wishes: a chosen version stays, then the newest of each identifier. */
static void c_proposal_wishes_add(CProposal *proposal) {
  uint32 i;
  uint32 at;
  uint32 first;
  uint32 end;

  for (i = 0U; i < proposal->wanted_count; i++) {
    const ConcordiaReference *reference = &proposal->wanted[i];

    for (at = c_proposal_item_find(proposal, reference->identifier); c_proposal_item_check(proposal, at, reference->identifier); at++) {
      if (reference->version != NULL && nexus_strings_string_equals(c_proposal_version_get(proposal->items[at].package), reference->version)) {
        c_proposal_wish_add(proposal, OWK_CHOSEN, at);
      }
    }
  }

  for (first = 0U; first < proposal->item_count; first = end) {
    for (end = first + 1U; c_proposal_item_check(proposal, end, proposal->items[first].identifier); end++) {
    }

    for (at = end; at > first + 1U; at--) {
      c_proposal_wish_add(proposal, OWK_UNCHOSEN, at - 1U);
    }
  }
}

static void c_proposal_change_add(CProposal *proposal, ConcordiaChangeKind kind, const char *subject, const char *from, const char *to) {
  ConcordiaChange change;

  change.kind    = kind;
  change.subject = subject;
  change.from    = from;
  change.to      = to;
  c_list_append(proposal->arena, (void **)&proposal->changes, &proposal->change_count, &proposal->change_capacity, &change, NEXUS_SIZEOF(change));
}

/* Summary: the profile a selection stands for, and how it differs from the given one. */
static ConcordiaProfile c_proposal_profile_create(CProposal *proposal, const boolean *chosen) {
  ConcordiaProfile profile;
  uint32           i;
  uint32           at;

  nexus_memory_bytes_clear(&profile, NEXUS_SIZEOF(profile));
  profile.name           = proposal->profile->name;
  proposal->change_count = 0U;

  for (i = 0U; i < proposal->wanted_count; i++) {
    const ConcordiaReference *reference = &proposal->wanted[i];
    const char               *before    = reference->version;
    const char               *version;
    uint32                    newest;

    newest = c_proposal_item_find(proposal, reference->identifier);

    for (at = newest; c_proposal_item_check(proposal, at, reference->identifier); at++) {
      if (chosen[at]) {
        break;
      }
    }

    version = c_proposal_version_get(proposal->items[at].package);

    if (before == NULL) {
      before = c_proposal_version_get(proposal->items[newest].package);
    }

    if (nexus_strings_string_equals(before, version)) {
      concordia_profile_enable(proposal->arena, &profile, reference->identifier, reference->version);
    } else {
      concordia_profile_enable(proposal->arena, &profile, reference->identifier, version);
      c_proposal_change_add(proposal, CCK_VERSION, reference->identifier, before, version);
    }
  }

  for (i = 0U; i < proposal->item_count; i++) {
    const char *identifier = proposal->items[i].identifier;
    const char *version    = c_proposal_version_get(proposal->items[i].package);

    if (!chosen[i]) {
      continue;
    }

    for (at = 0U; at < proposal->wanted_count; at++) {
      if (nexus_strings_string_equals(proposal->wanted[at].identifier, identifier)) {
        break;
      }
    }

    if (at == proposal->wanted_count) {
      concordia_profile_enable(proposal->arena, &profile, identifier, i == c_proposal_item_find(proposal, identifier) ? NULL : version);
      c_proposal_change_add(proposal, CCK_ENABLE, identifier, NULL, version);
    }
  }

  return profile;
}

static void c_proposal_issue_add(CProposal *proposal, const ConcordiaIssue *issue) {
  c_list_append(proposal->arena, (void **)&proposal->issues, &proposal->issue_count, &proposal->issue_capacity, issue, NEXUS_SIZEOF(*issue));
}

/* Summary: why nothing can be chosen, in package terms. */
static void c_proposal_conflict_report(CProposal *proposal, const OrdoProblem *problem, const OrdoSolution *solution, uint64 step_limit) {
  OrdoConflict conflict;
  uint32       i;
  uint32       at;

  conflict = ordo_conflict_compute(proposal->scratch, problem, solution, ORDO_INDEX_NONE, step_limit);

  for (i = 0U; i < conflict.constraint_count; i++) {
    const CProposalReason *reason = &proposal->reasons[conflict.constraints[i]];

    for (at = 0U; at < reason->count; at++) {
      c_proposal_issue_add(proposal, &reason->issues[at]);
    }
  }
}

const ConcordiaProposal *concordia_proposal_compute(NexusDataArena *arena, const ConcordiaCatalog *catalog, const ConcordiaProfile *profile,
                                                    const ConcordiaProposalOptions *options) {
  NexusDataArena       scratch;
  CProposal            proposal;
  OrdoProblem          problem;
  OrdoSolution         solution;
  const ConcordiaPlan *plan;
  ConcordiaProposal   *result;
  uint64               step_limit;
  uint32               i;

  NEXUS_PROGRAM_PRECONDITION(arena != NULL && catalog != NULL && profile != NULL, "concordia_proposal_compute: NULL argument");

  nexus_data_arena_initialize(&scratch);
  nexus_memory_bytes_clear(&proposal, NEXUS_SIZEOF(proposal));
  proposal.arena   = arena;
  proposal.scratch = &scratch;
  proposal.catalog = catalog;
  proposal.profile = profile;

  result = (ConcordiaProposal *)nexus_data_arena_allocate(arena, NEXUS_SIZEOF(*result));
  nexus_memory_bytes_clear(result, NEXUS_SIZEOF(*result));
  step_limit = options == NULL || options->step_limit == 0U ? ORDO_STEP_LIMIT_DEFAULT : options->step_limit;

  c_proposal_wanted_collect(&proposal);
  plan = concordia_plan_compute(arena, catalog, profile);

  if (plan->count == proposal.wanted_count) {
    result->status = CPS_UNCHANGED;
    result->issues = plan->issues;
    nexus_data_arena_release(&scratch);

    return result;
  }

  c_proposal_items_collect(&proposal);
  c_proposal_versions_limit(&proposal);
  c_proposal_wanted_require(&proposal);
  c_proposal_requirements_add(&proposal);
  c_proposal_wishes_add(&proposal);

  problem.item_count       = proposal.item_count;
  problem.constraint_count = proposal.constraint_count;
  problem.constraints      = proposal.constraints;
  problem.wish_count       = proposal.wish_count;
  problem.wishes           = proposal.wishes;
  solution                 = ordo_solution_compute(&scratch, &problem, step_limit);

  if (solution.status == OSS_SOLVED) {
    result->status       = CPS_PROPOSED;
    result->profile      = c_proposal_profile_create(&proposal, solution.chosen);
    result->changes      = proposal.changes;
    result->change_count = proposal.change_count;
    result->issues       = concordia_plan_compute(arena, catalog, &result->profile)->issues;
  } else if (solution.status == OSS_IMPOSSIBLE) {
    result->status = CPS_IMPOSSIBLE;

    /* The catalog's issues lead a plan's: a rejected package says why a requirement is missing. */
    for (i = 0U; i < concordia_catalog_issues_get(catalog).count; i++) {
      c_proposal_issue_add(&proposal, &plan->issues.items[i]);
    }

    c_proposal_conflict_report(&proposal, &problem, &solution, step_limit);
    result->issues.items = proposal.issues;
    result->issues.count = proposal.issue_count;
  } else {
    result->status = CPS_GAVE_UP;
    result->issues = plan->issues;
  }

  nexus_data_arena_release(&scratch);

  return result;
}
