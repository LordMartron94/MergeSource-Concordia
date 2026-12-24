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

  CProposalItem *items; /* the installed packages; the numbers after them are the overrides below */
  uint32         item_count;

  ConcordiaOverride *ignores; /* the overrides a proposal may add, each one more item */
  uint32             ignore_count;
  uint32             ignore_capacity;
  uint32             allowed;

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
Summary: what lifts a rule that the profile could override. TRUE when it already
  does, so that there is no rule. Else, with leave to ignore, the override is
  added to any as an item of its own.
*/
static boolean c_proposal_ignore_add(CProposal *proposal, CProposalSet *any, ConcordiaOverrideKind kind, const char *subject, const char *other,
                                     const NexusSemanticVersion *version) {
  ConcordiaOverride override;
  uint32            i;
  boolean           is_overridden;

  is_overridden = kind == COK_IGNORE_INCOMPATIBILITY ? c_plan_ignored_check(proposal->profile, subject, version)
                                                     : c_plan_override_check(proposal->profile, kind, subject, other);

  if (is_overridden || (proposal->allowed & CONCORDIA_PROPOSE_IGNORE) == 0U) {
    return is_overridden;
  }

  for (i = 0U; i < proposal->ignore_count; i++) {
    const ConcordiaOverride *found = &proposal->ignores[i];

    if (found->kind == kind && nexus_strings_string_equals(found->subject, subject) &&
        (other == NULL || nexus_strings_string_equals(found->other, other))) {
      break;
    }
  }

  if (i == proposal->ignore_count) {
    override.kind    = kind;
    override.subject = subject;
    override.other   = other;
    c_list_append(proposal->scratch, (void **)&proposal->ignores, &proposal->ignore_count, &proposal->ignore_capacity, &override,
                  NEXUS_SIZEOF(override));
  }

  c_proposal_set_add(proposal, any, proposal->item_count + i);

  return FALSE;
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

/* Summary: TRUE when the profile chooses identifier to provide some name. */
static boolean c_proposal_choice_check(const CProposal *proposal, const char *identifier) {
  uint32 i;

  for (i = 0U; i < proposal->profile->override_count; i++) {
    const ConcordiaOverride *override = &proposal->profile->overrides[i];

    if (override->kind == COK_CHOOSE_PROVIDER && override->other != NULL && nexus_strings_string_equals(override->other, identifier)) {
      return TRUE;
    }
  }

  return FALSE;
}

/*
Summary: each enabled identifier stays enabled, at some version: a rule, or with
  leave to disable the highest wishes, a chosen provider before the others and
  then the one enabled first.
*/
static void c_proposal_wanted_require(CProposal *proposal) {
  uint32 turn;
  uint32 i;
  uint32 at;

  for (turn = 0U; turn < 2U; turn++) {
    for (i = 0U; i < proposal->wanted_count; i++) {
      const char     *identifier = proposal->wanted[i].identifier;
      CProposalSet    versions;
      CProposalReason reason;
      uint32          constraint;

      if (c_proposal_choice_check(proposal, identifier) != (turn == 0U)) {
        continue;
      }

      nexus_memory_bytes_clear(&versions, NEXUS_SIZEOF(versions));
      nexus_memory_bytes_clear(&reason, NEXUS_SIZEOF(reason));

      for (at = c_proposal_item_find(proposal, identifier); c_proposal_item_check(proposal, at, identifier); at++) {
        c_proposal_set_add(proposal, &versions, at);
      }

      if (versions.count == 0U) {
        reason = c_proposal_reason_create(proposal, CIK_MISSING_REQUIREMENT, identifier, NULL, C_FAULT_NOT_INSTALLED);
      }

      constraint = c_proposal_constraint_add(proposal, NULL, 0U, &versions, reason);

      if ((proposal->allowed & CONCORDIA_PROPOSE_DISABLE) != 0U) {
        c_proposal_wish_add(proposal, OWK_CONSTRAINT, constraint);
      }
    }
  }
}

/* Summary: TRUE when item's version is in range; NULL takes every version. */
static boolean c_proposal_range_check(const CProposal *proposal, uint32 item, const char *range) {
  boolean holds = TRUE;

  /* The range was checked with the manifest, so it parses. */
  if (range != NULL && !c_version_range_parse(range, proposal->items[item].package->version, &holds)) {
    NEXUS_PROGRAM_PANIC("the version range \"%s\" of a verified manifest does not parse", range);
  }

  return holds;
}

/* Summary: every item that provides name. */
static CProposalSet c_proposal_providers_collect(CProposal *proposal, const char *name) {
  CProposalSet providers;
  uint32       i;

  nexus_memory_bytes_clear(&providers, NEXUS_SIZEOF(providers));

  for (i = 0U; i < proposal->item_count; i++) {
    if (c_plan_provision_find(proposal->items[i].package, name) != NULL) {
      c_proposal_set_add(proposal, &providers, i);
    }
  }

  return providers;
}

/*
Summary: what one entry of an item's "requires" asks, as a plan reads it: the
  package of that identifier where it is enabled, else any provider of the name.
*/
static void c_proposal_requirement_add(CProposal *proposal, uint32 item, const NexusJson *entry) {
  const char     *named   = nexus_json_member_text_get(entry, C_MEMBER_ID);
  const char     *range   = nexus_json_member_text_get(entry, C_MEMBER_VERSION);
  const char     *package = proposal->items[item].identifier;
  OrdoItems       when[2];
  CProposalSet    any;
  CProposalSet    ignoring;
  CProposalSet    providers;
  CProposalReason reason;
  CProposalReason named_reason;
  boolean         is_lifted;
  uint32          first;
  uint32          i;

  nexus_memory_bytes_clear(&any, NEXUS_SIZEOF(any));
  nexus_memory_bytes_clear(&ignoring, NEXUS_SIZEOF(ignoring));
  is_lifted = c_proposal_ignore_add(proposal, &ignoring, COK_IGNORE_VERSION, package, named, NULL);
  providers = c_proposal_providers_collect(proposal, named);
  first     = c_proposal_item_find(proposal, named);
  when[0]   = c_proposal_one(proposal, item);

  for (i = first; c_proposal_item_check(proposal, i, named); i++) {
    if (c_proposal_range_check(proposal, i, range)) {
      c_proposal_set_add(proposal, &any, i);
    }
  }

  named_reason = c_proposal_reason_create(proposal, CIK_WRONG_VERSION, package, named, C_FAULT_NAME_VERSION);

  if (!is_lifted) {
    CProposalSet lifting = ignoring;

    /* A version that the range refuses takes an override, and so does a provider of a ranged name. */
    reason = c_proposal_reason_create(proposal, CIK_WRONG_VERSION, package, named, range);

    for (i = first; c_proposal_item_check(proposal, i, named); i++) {
      if (!c_proposal_range_check(proposal, i, range)) {
        when[1] = c_proposal_one(proposal, i);
        (void)c_proposal_constraint_add(proposal, when, 2U, &lifting, reason);
      }
    }

    if (range != NULL && providers.count > 0U) {
      CProposalSet met;

      nexus_memory_bytes_clear(&met, NEXUS_SIZEOF(met));

      for (i = 0U; i < any.count; i++) {
        c_proposal_set_add(proposal, &met, any.items[i]);
      }

      for (i = 0U; i < ignoring.count; i++) {
        c_proposal_set_add(proposal, &met, ignoring.items[i]);
      }

      when[1].items = providers.items;
      when[1].count = providers.count;
      (void)c_proposal_constraint_add(proposal, when, 2U, &met, named_reason);
    }
  }

  /* What can meet it at all, with or without an override. */
  for (i = first; c_proposal_item_check(proposal, i, named); i++) {
    if ((is_lifted || ignoring.count > 0U) && !c_proposal_range_check(proposal, i, range)) {
      c_proposal_set_add(proposal, &any, i);
    }
  }

  if (range == NULL || is_lifted || ignoring.count > 0U) {
    for (i = 0U; i < providers.count; i++) {
      c_proposal_set_add(proposal, &any, providers.items[i]);
    }
  }

  if (first < proposal->item_count) {
    reason = c_proposal_reason_create(proposal, CIK_WRONG_VERSION, package, named, range);
  } else if (providers.count > 0U && range != NULL) {
    reason = named_reason;
  } else {
    reason = c_proposal_reason_create(proposal, CIK_MISSING_REQUIREMENT, package, named, range);
  }

  (void)c_proposal_constraint_add(proposal, when, 1U, &any, reason);
}

/* Summary: the items that resolve the incompatibility at this version and that the profile does not switch off. */
static void c_proposal_resolvers_add(CProposal *proposal, CProposalSet *any, const char *incompatibility, const NexusSemanticVersion *version) {
  uint32 i;

  for (i = 0U; i < proposal->item_count; i++) {
    if (!c_plan_override_check(proposal->profile, COK_IGNORE_RESOLVER, proposal->items[i].identifier, NULL) &&
        c_plan_resolves_check(proposal->items[i].package, incompatibility, version)) {
      c_proposal_set_add(proposal, any, i);
    }
  }
}

/* Summary: the profile's position of an identifier; past the last for one it does not enable. */
static uint32 c_proposal_position_get(const CProposal *proposal, const char *identifier) {
  uint32 i;

  for (i = 0U; i < proposal->wanted_count; i++) {
    if (nexus_strings_string_equals(proposal->wanted[i].identifier, identifier)) {
      break;
    }
  }

  return i;
}

/* Summary: the clash of two identifiers, said of the one that a plan would leave out: the later one. */
static CProposalReason c_proposal_clash_create(const CProposal *proposal, const char *first, const char *second, const char *incompatibility,
                                               const char *detail) {
  boolean         is_later = c_proposal_position_get(proposal, first) > c_proposal_position_get(proposal, second);
  CProposalReason reason;
  ConcordiaIssue  issue;
  ConcordiaIssue *held;

  reason = c_proposal_reason_create(proposal, CIK_INCOMPATIBLE, is_later ? first : second, is_later ? second : first, detail);
  issue                 = reason.issues[0];
  issue.incompatibility = incompatibility;
  held                  = (ConcordiaIssue *)nexus_data_arena_allocate(proposal->arena, NEXUS_SIZEOF(*held));
  *held                 = issue;
  reason.issues         = held;

  return reason;
}

/*
Summary: one declaration of a "breaks" incompatibility: with its declarer and
  every party chosen, something lifts it. A newer declaration takes its place,
  and of one version the one that comes first.
*/
static void c_proposal_record_add(CProposal *proposal, uint32 declarer, const NexusJson *record) {
  const char      *identifier = nexus_json_member_text_get(record, C_MEMBER_ID);
  const NexusJson *parties    = nexus_json_member_get(record, C_MEMBER_PARTIES);
  const char      *first      = NULL;
  const char      *second     = NULL;

  NexusSemanticVersion version;
  NexusSemanticVersion other_version;
  OrdoItems           *when;
  CProposalSet         any;
  uint32               i;
  uint32               at;

  if (!nexus_strings_string_equals(nexus_json_member_text_get(record, C_MEMBER_SEVERITY), C_SEVERITY_BREAKS)) {
    return;
  }

  nexus_memory_bytes_clear(&any, NEXUS_SIZEOF(any));
  when    = (OrdoItems *)nexus_data_arena_allocate(proposal->scratch, (uint_large)(parties->count + 1U) * NEXUS_SIZEOF(*when));
  when[0] = c_proposal_one(proposal, declarer);

  for (i = 0U; i < parties->count; i++) {
    const char  *party = nexus_json_member_text_get(parties->items[i], C_MEMBER_ID);
    const char  *range = nexus_json_member_text_get(parties->items[i], C_MEMBER_VERSION);
    CProposalSet versions;

    nexus_memory_bytes_clear(&versions, NEXUS_SIZEOF(versions));

    for (at = c_proposal_item_find(proposal, party); c_proposal_item_check(proposal, at, party); at++) {
      if (c_proposal_range_check(proposal, at, range)) {
        c_proposal_set_add(proposal, &versions, at);
      }
    }

    when[i + 1U].items = versions.items;
    when[i + 1U].count = versions.count;

    if (first == NULL) {
      first = party;
    } else if (!nexus_strings_string_equals(first, party)) {
      second = party;
    }
  }

  /* One package alone clashes with nothing. */
  if (second == NULL) {
    return;
  }

  /* The version was checked with the manifest, so it parses. */
  if (!c_version_parse(nexus_json_member_text_get(record, C_MEMBER_VERSION), &version)) {
    NEXUS_PROGRAM_PANIC("an incompatibility version of a verified manifest does not parse");
  }

  if (c_proposal_ignore_add(proposal, &any, COK_IGNORE_INCOMPATIBILITY, identifier, NULL, &version)) {
    return;
  }

  c_proposal_resolvers_add(proposal, &any, identifier, &version);

  for (i = 0U; i < proposal->item_count; i++) {
    const NexusJson *entries = nexus_json_member_get(proposal->items[i].package->manifest, C_MEMBER_INCOMPATIBILITIES);

    for (at = 0U; entries != NULL && at < entries->count; at++) {
      if (!nexus_strings_string_equals(nexus_json_member_text_get(entries->items[at], C_MEMBER_ID), identifier)) {
        continue;
      }

      if (!c_version_parse(nexus_json_member_text_get(entries->items[at], C_MEMBER_VERSION), &other_version)) {
        NEXUS_PROGRAM_PANIC("an incompatibility version of a verified manifest does not parse");
      }

      if (other_version > version || (other_version == version && i < declarer)) {
        c_proposal_set_add(proposal, &any, i);
      }
    }
  }

  (void)c_proposal_constraint_add(proposal, when, parties->count + 1U, &any,
                                  c_proposal_clash_create(proposal, first, second, identifier,
                                                          nexus_json_member_text_get(record, C_MEMBER_REASON)));
}

static void c_proposal_records_add(CProposal *proposal) {
  const NexusJson *entries;
  uint32           i;
  uint32           at;

  for (i = 0U; i < proposal->item_count; i++) {
    entries = nexus_json_member_get(proposal->items[i].package->manifest, C_MEMBER_INCOMPATIBILITIES);

    for (at = 0U; entries != NULL && at < entries->count; at++) {
      c_proposal_record_add(proposal, i, entries->items[at]);
    }
  }
}

/*
Summary: what one entry of an item's "provides" rules out: a package of that
  name, and, when exclusive, every other provider.
*/
static void c_proposal_provision_add(CProposal *proposal, uint32 item, const NexusJson *entry) {
  const char      *name         = nexus_json_member_text_get(entry, C_MEMBER_NAME);
  const NexusJson *is_exclusive = nexus_json_member_get(entry, C_MEMBER_EXCLUSIVE);
  const char      *package      = proposal->items[item].identifier;
  OrdoItems        when[2];
  CProposalSet     none;
  CProposalSet     lifting;
  CProposalSet     providers;
  uint32           i;

  nexus_memory_bytes_clear(&none, NEXUS_SIZEOF(none));
  when[0] = c_proposal_one(proposal, item);

  for (i = c_proposal_item_find(proposal, name); c_proposal_item_check(proposal, i, name); i++) {
    CProposalReason reason = c_proposal_clash_create(proposal, package, name, NULL,
                                                     c_text_join(proposal->arena, name, C_FAULT_NAME_TAKEN, ""));

    /* A package that provides its own name never loads. */
    when[1] = c_proposal_one(proposal, i);
    (void)c_proposal_constraint_add(proposal, when, nexus_strings_string_equals(package, name) ? 1U : 2U, &none, reason);

    if (nexus_strings_string_equals(package, name)) {
      break;
    }
  }

  if (is_exclusive == NULL || !is_exclusive->boolean_value) {
    return;
  }

  nexus_memory_bytes_clear(&lifting, NEXUS_SIZEOF(lifting));

  if (c_proposal_ignore_add(proposal, &lifting, COK_IGNORE_INCOMPATIBILITY, name, NULL, NULL)) {
    return;
  }

  c_proposal_resolvers_add(proposal, &lifting, name, NULL);
  providers = c_proposal_providers_collect(proposal, name);

  for (i = 0U; i < providers.count; i++) {
    const char      *other = proposal->items[providers.items[i]].identifier;
    const NexusJson *also;

    also = nexus_json_member_get(c_plan_provision_find(proposal->items[providers.items[i]].package, name), C_MEMBER_EXCLUSIVE);

    /* Of two exclusive providers, one rule is enough. */
    if (nexus_strings_string_equals(other, package) || (also != NULL && also->boolean_value && providers.items[i] < item)) {
      continue;
    }

    when[1] = c_proposal_one(proposal, providers.items[i]);
    (void)c_proposal_constraint_add(proposal, when, 2U, &lifting,
                                    c_proposal_clash_create(proposal, package, other, name,
                                                            c_text_join(proposal->arena, C_FAULT_EXCLUSIVE, name, "")));
  }
}

static void c_proposal_provisions_add(CProposal *proposal) {
  const NexusJson *entries;
  uint32           i;
  uint32           at;

  for (i = 0U; i < proposal->item_count; i++) {
    entries = nexus_json_member_get(proposal->items[i].package->manifest, C_MEMBER_PROVIDES);

    for (at = 0U; entries != NULL && at < entries->count; at++) {
      c_proposal_provision_add(proposal, i, entries->items[at]);
    }
  }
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

/*
Summary: the ranked wishes below those that keep packages enabled: ignore
  nothing, keep a chosen version, enable no other than the chosen provider, then
  the newest of each identifier.
*/
static void c_proposal_wishes_add(CProposal *proposal) {
  uint32 i;
  uint32 at;
  uint32 first;
  uint32 end;

  for (i = 0U; i < proposal->ignore_count; i++) {
    c_proposal_wish_add(proposal, OWK_UNCHOSEN, proposal->item_count + i);
  }

  for (i = 0U; i < proposal->wanted_count; i++) {
    const ConcordiaReference *reference = &proposal->wanted[i];

    for (at = c_proposal_item_find(proposal, reference->identifier); c_proposal_item_check(proposal, at, reference->identifier); at++) {
      if (reference->version != NULL && nexus_strings_string_equals(c_proposal_version_get(proposal->items[at].package), reference->version)) {
        c_proposal_wish_add(proposal, OWK_CHOSEN, at);
      }
    }
  }

  for (i = 0U; i < proposal->profile->override_count; i++) {
    const ConcordiaOverride *override = &proposal->profile->overrides[i];

    if (override->kind != COK_CHOOSE_PROVIDER || override->other == NULL) {
      continue;
    }

    for (at = 0U; at < proposal->item_count; at++) {
      const char *identifier = proposal->items[at].identifier;

      if (c_plan_provision_find(proposal->items[at].package, override->subject) != NULL &&
          !nexus_strings_string_equals(identifier, override->other) && c_proposal_position_get(proposal, identifier) == proposal->wanted_count) {
        c_proposal_wish_add(proposal, OWK_UNCHOSEN, at);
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

/*
Summary: the one chosen item that provides name, or the item count when there is
  none or several.
*/
static uint32 c_proposal_supplier_find(const CProposal *proposal, const char *name, const boolean *chosen) {
  uint32 supplier = proposal->item_count;
  uint32 i;

  for (i = 0U; i < proposal->item_count; i++) {
    if (chosen[i] && c_plan_provision_find(proposal->items[i].package, name) != NULL) {
      if (supplier < proposal->item_count) {
        return proposal->item_count;
      }

      supplier = i;
    }
  }

  return supplier;
}

/* Summary: TRUE when the catalog has providers of name under several identifiers. */
static boolean c_proposal_rival_check(const CProposal *proposal, const char *name) {
  const char *first = NULL;
  uint32      i;

  for (i = 0U; i < proposal->item_count; i++) {
    if (c_plan_provision_find(proposal->items[i].package, name) == NULL) {
      continue;
    }

    if (first != NULL && !nexus_strings_string_equals(first, proposal->items[i].identifier)) {
      return TRUE;
    }

    first = proposal->items[i].identifier;
  }

  return FALSE;
}

/*
Summary: records the provider of an exclusive name that the selection took: where
  the profile chose another, or chose none among several and this one is new.
*/
static void c_proposal_provider_choose(CProposal *proposal, ConcordiaProfile *profile, const char *name, const boolean *chosen) {
  uint32            supplier = c_proposal_supplier_find(proposal, name, chosen);
  const char       *before   = NULL;
  const NexusJson  *is_exclusive;
  ConcordiaOverride override;
  uint32            i;

  if (supplier == proposal->item_count) {
    return;
  }

  is_exclusive = nexus_json_member_get(c_plan_provision_find(proposal->items[supplier].package, name), C_MEMBER_EXCLUSIVE);

  if (is_exclusive == NULL || !is_exclusive->boolean_value) {
    return;
  }

  for (i = 0U; i < profile->override_count; i++) {
    if (profile->overrides[i].kind == COK_CHOOSE_PROVIDER && nexus_strings_string_equals(profile->overrides[i].subject, name)) {
      before = profile->overrides[i].other;
      break;
    }
  }

  if (before != NULL ? nexus_strings_string_equals(before, proposal->items[supplier].identifier)
                     : c_proposal_position_get(proposal, proposal->items[supplier].identifier) < proposal->wanted_count ||
                           !c_proposal_rival_check(proposal, name)) {
    return;
  }

  override.kind    = COK_CHOOSE_PROVIDER;
  override.subject = name;

  for (i = 0U; i < profile->override_count; i++) {
    if (profile->overrides[i].kind == COK_CHOOSE_PROVIDER && nexus_strings_string_equals(profile->overrides[i].subject, name)) {
      override.other = profile->overrides[i].other;
      concordia_profile_override_remove(proposal->arena, profile, &override);
      i--; /* the next one has moved here; at 0 this wraps and the loop brings it back */
    }
  }

  override.other = proposal->items[supplier].identifier;
  concordia_profile_override_add(proposal->arena, profile, &override);
  c_proposal_change_add(proposal, CCK_PROVIDER, name, before, override.other);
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

    if (before == NULL && newest < proposal->item_count) {
      before = c_proposal_version_get(proposal->items[newest].package);
    }

    if (!c_proposal_item_check(proposal, at, reference->identifier)) {
      c_proposal_change_add(proposal, CCK_DISABLE, reference->identifier, before, NULL);
      continue;
    }

    version = c_proposal_version_get(proposal->items[at].package);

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

  for (i = 0U; i < proposal->profile->override_count; i++) {
    concordia_profile_override_add(proposal->arena, &profile, &proposal->profile->overrides[i]);
  }

  /* One change for each name, at the first chosen package that requires it. */
  for (i = 0U; i < proposal->item_count; i++) {
    const NexusJson *entries = nexus_json_member_get(proposal->items[i].package->manifest, C_MEMBER_REQUIRES);

    for (at = 0U; chosen[i] && entries != NULL && at < entries->count; at++) {
      const char *named = nexus_json_member_text_get(entries->items[at], C_MEMBER_ID);
      uint32      seen;

      for (seen = 0U; seen < proposal->change_count; seen++) {
        if (proposal->changes[seen].kind == CCK_PROVIDER && nexus_strings_string_equals(proposal->changes[seen].subject, named)) {
          break;
        }
      }

      if (seen == proposal->change_count) {
        c_proposal_provider_choose(proposal, &profile, named, chosen);
      }
    }
  }

  for (i = 0U; i < proposal->ignore_count; i++) {
    if (chosen[proposal->item_count + i]) {
      concordia_profile_override_add(proposal->arena, &profile, &proposal->ignores[i]);
      c_proposal_change_add(proposal, CCK_OVERRIDE, proposal->ignores[i].subject, NULL, proposal->ignores[i].other);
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
  proposal.allowed = options == NULL ? 0U : options->allowed;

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
  c_proposal_records_add(&proposal);
  c_proposal_provisions_add(&proposal);
  c_proposal_wishes_add(&proposal);

  problem.item_count       = proposal.item_count + proposal.ignore_count;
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
