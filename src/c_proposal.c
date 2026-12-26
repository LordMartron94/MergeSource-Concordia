#include <nexus.h>
#include <ordo.h>

#include "../concordia.h"
#include "./c_internal.h"

/*
One installed package is one item. The items are numbered by identifier, newest
version first, which is how Ordo breaks ties. The identifier comes first, for
nexus_strings_string_pointer_compare.
*/
typedef struct CProposalItem {
  const char             *identifier;
  const ConcordiaPackage *package;
} CProposalItem;

/* What a constraint means in package terms, for the conflict that names it. */
typedef struct CProposalReason {
  NexusDataList *issues;     /* ConcordiaIssue; NULL when there is nothing to say */
  boolean        is_premise; /* no fault by itself: said when a conflict has nothing else to say */
} CProposalReason;

typedef struct CProposal {
  NexusDataArena         *arena;
  NexusDataArena         *scratch;
  const ConcordiaCatalog *catalog;
  const ConcordiaProfile *profile;
  uint32                  allowed;

  NexusDataList *items;       /* CProposalItem, the installed packages; the numbers after them are the overrides below */
  NexusDataList *ignores;     /* ConcordiaOverride, what a proposal may add, each one more item */
  NexusDataList *wanted;      /* ConcordiaReference, what the profile enables, once each, in its order */
  NexusDataList *constraints; /* OrdoConstraint */
  NexusDataList *reasons;     /* CProposalReason, one per constraint */
  NexusDataList *wishes;      /* OrdoWish */
  NexusDataList *changes;     /* ConcordiaChange, in the arena of the result */
  NexusDataList *issues;      /* ConcordiaIssue, in the arena of the result */
} CProposal;

static uint32 c_proposal_item_count(const CProposal *proposal) {
  return (uint32)nexus_data_list_length_get(proposal->items);
}

static CProposalItem *c_proposal_item_get(const CProposal *proposal, uint32 item) {
  return (CProposalItem *)nexus_data_list_at(proposal->items, item);
}

static uint32 c_proposal_ignore_count(const CProposal *proposal) {
  return (uint32)nexus_data_list_length_get(proposal->ignores);
}

static const ConcordiaOverride *c_proposal_ignore_get(const CProposal *proposal, uint32 index) {
  return (const ConcordiaOverride *)nexus_data_list_at_const(proposal->ignores, index);
}

static uint32 c_proposal_wanted_count(const CProposal *proposal) {
  return (uint32)nexus_data_list_length_get(proposal->wanted);
}

static const ConcordiaReference *c_proposal_wanted_get(const CProposal *proposal, uint32 index) {
  return (const ConcordiaReference *)nexus_data_list_at_const(proposal->wanted, index);
}

static NexusDataList *c_proposal_set_create(const CProposal *proposal) {
  return nexus_data_list_create_in_arena(proposal->scratch, NEXUS_SIZEOF(uint32), 0U);
}

static void c_proposal_set_add(NexusDataList *set, uint32 item) {
  (void)nexus_data_list_append(set, &item);
}

static void c_proposal_set_extend(NexusDataList *set, const NexusDataList *other) {
  uint_large i;

  for (i = 0U; i < nexus_data_list_length_get(other); i++) {
    (void)nexus_data_list_append(set, nexus_data_list_at_const(other, i));
  }
}

static uint32 c_proposal_set_count(const NexusDataList *set) {
  return (uint32)nexus_data_list_length_get(set);
}

static uint32 c_proposal_set_get(const NexusDataList *set, uint_large index) {
  return *(const uint32 *)nexus_data_list_at_const(set, index);
}

/* Summary: the set as Ordo takes one. It does not follow the set as that grows. */
static OrdoItems c_proposal_set_view(const NexusDataList *set) {
  OrdoItems items;

  items.items = (const uint32 *)nexus_data_list_data_get_const(set);
  items.count = c_proposal_set_count(set);

  return items;
}

static const char *c_proposal_version_get(const ConcordiaPackage *package) {
  return nexus_json_member_text_get(package->manifest, C_MEMBER_VERSION);
}

/* Summary: the newest item of identifier, or the item count. The others of that identifier follow it. */
static uint32 c_proposal_item_find(const CProposal *proposal, const char *identifier) {
  uint32 i;

  for (i = 0U; i < c_proposal_item_count(proposal); i++) {
    if (nexus_strings_string_equals(c_proposal_item_get(proposal, i)->identifier, identifier)) {
      break;
    }
  }

  return i;
}

/* Summary: TRUE when item is one of identifier's. */
static boolean c_proposal_item_check(const CProposal *proposal, uint32 item, const char *identifier) {
  return item < c_proposal_item_count(proposal) && nexus_strings_string_equals(c_proposal_item_get(proposal, item)->identifier, identifier);
}

/* Summary: by identifier, then the newest version first. */
static int32 c_proposal_item_compare(const void *left, const void *right, void *user_data) {
  const CProposalItem *first  = (const CProposalItem *)left;
  const CProposalItem *second = (const CProposalItem *)right;
  int32                order;

  order = nexus_strings_string_pointer_compare(left, right, user_data);

  if (order == 0 && first->package->version != second->package->version) {
    order = first->package->version > second->package->version ? -1 : 1;
  }

  return order;
}

static void c_proposal_items_collect(CProposal *proposal) {
  uint32 i;

  for (i = 0U; i < concordia_catalog_package_count(proposal->catalog); i++) {
    CProposalItem item;

    item.package    = concordia_catalog_package_get(proposal->catalog, i);
    item.identifier = item.package->identifier;
    (void)nexus_data_list_append(proposal->items, &item);
  }

  nexus_data_list_sort(proposal->items, c_proposal_item_compare, NULL);
}

/* Summary: the profile's references; of two to one identifier the first holds, as in a plan. */
static void c_proposal_wanted_collect(CProposal *proposal) {
  uint32 i;
  uint32 at;

  for (i = 0U; i < proposal->profile->enabled_count; i++) {
    for (at = 0U; at < c_proposal_wanted_count(proposal); at++) {
      if (nexus_strings_string_equals(c_proposal_wanted_get(proposal, at)->identifier, proposal->profile->enabled[i].identifier)) {
        break;
      }
    }

    if (at == c_proposal_wanted_count(proposal)) {
      (void)nexus_data_list_append(proposal->wanted, &proposal->profile->enabled[i]);
    }
  }
}

/* Summary: an issue of one package, in the arena; other and detail may be NULL. */
static CProposalReason c_proposal_reason_create(const CProposal *proposal, ConcordiaIssueKind kind, const char *package, const char *other,
                                                const char *detail) {
  CProposalReason reason;
  ConcordiaIssue  issue = c_issue_create(kind, package, other, detail);

  reason.issues     = nexus_data_list_create_in_arena(proposal->arena, NEXUS_SIZEOF(ConcordiaIssue), 1U);
  reason.is_premise = FALSE;
  (void)nexus_data_list_append(reason.issues, &issue);

  return reason;
}

/*
Summary: what lifts a rule that the profile could override. TRUE when it already
  does, so that there is no rule. Else, with leave to ignore, the override is
  added to any as an item of its own.
*/
static boolean c_proposal_ignore_add(CProposal *proposal, NexusDataList *any, ConcordiaOverrideKind kind, const char *subject, const char *other,
                                     const NexusSemanticVersion *version) {
  ConcordiaOverride override;
  uint32            i;
  boolean           is_overridden;

  is_overridden = kind == COK_IGNORE_INCOMPATIBILITY ? c_plan_ignored_check(proposal->profile, subject, version)
                                                     : c_profile_override_check(proposal->profile, kind, subject, other);

  if (is_overridden || (proposal->allowed & CONCORDIA_PROPOSE_IGNORE) == 0U) {
    return is_overridden;
  }

  for (i = 0U; i < c_proposal_ignore_count(proposal); i++) {
    const ConcordiaOverride *found = c_proposal_ignore_get(proposal, i);

    if (found->kind == kind && nexus_strings_string_equals(found->subject, subject) &&
        (other == NULL || nexus_strings_string_equals(found->other, other))) {
      break;
    }
  }

  if (i == c_proposal_ignore_count(proposal)) {
    override.kind    = kind;
    override.subject = subject;
    override.other   = other;
    (void)nexus_data_list_append(proposal->ignores, &override);
  }

  c_proposal_set_add(any, c_proposal_item_count(proposal) + i);

  return FALSE;
}

/*
Summary: adds "if every set of when has a chosen item, one of any is chosen" and
  gives its number. The sets of when are copied. any stays where it is.
*/
static uint32 c_proposal_constraint_add(CProposal *proposal, const OrdoItems *when, uint32 when_count, const NexusDataList *any,
                                        CProposalReason reason) {
  OrdoConstraint constraint;
  OrdoItems     *sets;

  /* Raw array: OrdoConstraint takes its sets as one. */
  sets = (OrdoItems *)nexus_data_arena_allocate(proposal->scratch, (uint_large)when_count * NEXUS_SIZEOF(*sets));

  if (when_count > 0U) {
    nexus_memory_bytes_copy(when, sets, (uint_large)when_count * NEXUS_SIZEOF(*sets));
  }

  constraint.kind       = OCK_IMPLIES;
  constraint.when       = sets;
  constraint.when_count = when_count;
  constraint.any        = c_proposal_set_view(any);
  (void)nexus_data_list_append(proposal->constraints, &constraint);
  (void)nexus_data_list_append(proposal->reasons, &reason);

  return (uint32)nexus_data_list_length_get(proposal->constraints) - 1U;
}

/* Summary: a set of one item, as a constraint's "when" holds it. */
static OrdoItems c_proposal_one(const CProposal *proposal, uint32 item) {
  NexusDataList *one = c_proposal_set_create(proposal);

  c_proposal_set_add(one, item);

  return c_proposal_set_view(one);
}

static void c_proposal_wish_add(CProposal *proposal, OrdoWishKind kind, uint32 index) {
  OrdoWish wish;

  wish.kind  = kind;
  wish.index = index;
  (void)nexus_data_list_append(proposal->wishes, &wish);
}

/* Summary: at most one version of an identifier. */
static void c_proposal_versions_limit(CProposal *proposal) {
  uint32 first;
  uint32 i;

  for (first = 0U; first < c_proposal_item_count(proposal); first = i) {
    NexusDataList  *versions = c_proposal_set_create(proposal);
    CProposalReason reason;
    uint32          constraint;

    nexus_memory_bytes_clear(&reason, NEXUS_SIZEOF(reason));

    for (i = first; c_proposal_item_check(proposal, i, c_proposal_item_get(proposal, first)->identifier); i++) {
      c_proposal_set_add(versions, i);
    }

    if (c_proposal_set_count(versions) < 2U) {
      continue;
    }

    constraint = c_proposal_constraint_add(proposal, NULL, 0U, versions, reason);

    ((OrdoConstraint *)nexus_data_list_at(proposal->constraints, constraint))->kind = OCK_AT_MOST_ONE;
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
    for (i = 0U; i < c_proposal_wanted_count(proposal); i++) {
      const char     *identifier = c_proposal_wanted_get(proposal, i)->identifier;
      NexusDataList  *versions;
      CProposalReason reason;
      uint32          constraint;

      if (c_proposal_choice_check(proposal, identifier) != (turn == 0U)) {
        continue;
      }

      versions = c_proposal_set_create(proposal);
      nexus_memory_bytes_clear(&reason, NEXUS_SIZEOF(reason));

      for (at = c_proposal_item_find(proposal, identifier); c_proposal_item_check(proposal, at, identifier); at++) {
        c_proposal_set_add(versions, at);
      }

      if (c_proposal_set_count(versions) == 0U) {
        reason = c_proposal_reason_create(proposal, CIK_NOT_INSTALLED, identifier, NULL, "it is not installed");
      }

      constraint = c_proposal_constraint_add(proposal, NULL, 0U, versions, reason);

      if ((proposal->allowed & CONCORDIA_PROPOSE_DISABLE) != 0U) {
        c_proposal_wish_add(proposal, OWK_CONSTRAINT, constraint);
      }
    }
  }
}

/* Summary: TRUE when item's version is in range; NULL takes every version. */
static boolean c_proposal_range_check(const CProposal *proposal, uint32 item, const char *range) {
  return c_version_range_holds(range, c_proposal_item_get(proposal, item)->package->version);
}

/* Summary: every item that provides name. */
static NexusDataList *c_proposal_providers_collect(CProposal *proposal, const char *name) {
  NexusDataList *providers = c_proposal_set_create(proposal);
  uint32         i;

  for (i = 0U; i < c_proposal_item_count(proposal); i++) {
    if (c_manifest_provision_find(c_proposal_item_get(proposal, i)->package, name) != NULL) {
      c_proposal_set_add(providers, i);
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
  const char     *package = c_proposal_item_get(proposal, item)->identifier;
  OrdoItems       when[2];
  NexusDataList  *any      = c_proposal_set_create(proposal);
  NexusDataList  *ignoring = c_proposal_set_create(proposal);
  NexusDataList  *providers;
  CProposalReason reason;
  CProposalReason named_reason;

  boolean is_lifted;
  boolean can_be_met;
  boolean has_package;
  boolean has_provider;
  uint32  first;
  uint32  i;

  is_lifted = c_proposal_ignore_add(proposal, ignoring, COK_IGNORE_VERSION, package, named, NULL);
  providers = c_proposal_providers_collect(proposal, named);
  first     = c_proposal_item_find(proposal, named);
  when[0]   = c_proposal_one(proposal, item);

  for (i = first; c_proposal_item_check(proposal, i, named); i++) {
    if (c_proposal_range_check(proposal, i, range)) {
      c_proposal_set_add(any, i);
    }
  }

  named_reason            = c_proposal_reason_create(proposal, CIK_WRONG_VERSION, package, named, C_FAULT_NAME_VERSION);
  named_reason.is_premise = TRUE; /* save where nothing else could meet the requirement */

  if (!is_lifted) {
    /* A version that the range refuses takes an override, and so does a provider of a ranged name. */
    reason            = c_proposal_reason_create(proposal, CIK_WRONG_VERSION, package, named, range);
    reason.is_premise = TRUE;

    for (i = first; c_proposal_item_check(proposal, i, named); i++) {
      if (!c_proposal_range_check(proposal, i, range)) {
        when[1] = c_proposal_one(proposal, i);
        (void)c_proposal_constraint_add(proposal, when, 2U, ignoring, reason);
      }
    }

    if (range != NULL && c_proposal_set_count(providers) > 0U) {
      NexusDataList *met = c_proposal_set_create(proposal);

      c_proposal_set_extend(met, any);
      c_proposal_set_extend(met, ignoring);
      when[1] = c_proposal_set_view(providers);
      (void)c_proposal_constraint_add(proposal, when, 2U, met, named_reason);
    }
  }

  /* What can meet it at all, with or without an override. */
  for (i = first; c_proposal_item_check(proposal, i, named); i++) {
    if ((is_lifted || c_proposal_set_count(ignoring) > 0U) && !c_proposal_range_check(proposal, i, range)) {
      c_proposal_set_add(any, i);
    }
  }

  if (range == NULL || is_lifted || c_proposal_set_count(ignoring) > 0U) {
    c_proposal_set_extend(any, providers);
  }

  can_be_met   = c_proposal_set_count(any) > 0U;
  has_package  = first < c_proposal_item_count(proposal);
  has_provider = c_proposal_set_count(providers) > 0U;

  if (can_be_met) {
    /* Something could meet it, so it is a fault only beside the others. */
    reason            = range != NULL ? c_proposal_reason_create(proposal, CIK_WRONG_VERSION, package, named, range)
                                      : c_proposal_reason_create(proposal, CIK_MISSING_REQUIREMENT, package, named, "it cannot load with the rest");
    reason.is_premise = TRUE;
  } else if (has_package) {
    /* The package is installed at no version in range. */
    reason = c_proposal_reason_create(proposal, CIK_WRONG_VERSION, package, named, range);
  } else if (has_provider) {
    /* Only providers of the name, which takes no range. */
    reason            = named_reason;
    reason.is_premise = FALSE;
  } else {
    reason = c_proposal_reason_create(proposal, CIK_MISSING_REQUIREMENT, package, named, range);
  }

  (void)c_proposal_constraint_add(proposal, when, 1U, any, reason);
}

/* Summary: the items that resolve the incompatibility at this version and that the profile does not switch off. */
static void c_proposal_resolvers_add(CProposal *proposal, NexusDataList *any, const char *incompatibility, const NexusSemanticVersion *version) {
  uint32 i;

  for (i = 0U; i < c_proposal_item_count(proposal); i++) {
    if (!c_profile_override_check(proposal->profile, COK_IGNORE_RESOLVER, c_proposal_item_get(proposal, i)->identifier, NULL) &&
        c_plan_resolves_check(c_proposal_item_get(proposal, i)->package, incompatibility, version)) {
      c_proposal_set_add(any, i);
    }
  }
}

/* Summary: the profile's position of an identifier; past the last for one it does not enable. */
static uint32 c_proposal_position_get(const CProposal *proposal, const char *identifier) {
  uint32 i;

  for (i = 0U; i < c_proposal_wanted_count(proposal); i++) {
    if (nexus_strings_string_equals(c_proposal_wanted_get(proposal, i)->identifier, identifier)) {
      break;
    }
  }

  return i;
}

/* Summary: the clash of two identifiers, said of the one that a plan would leave out: the later one. */
static CProposalReason c_proposal_clash_create(const CProposal *proposal, const char *first, const char *second, const char *incompatibility,
                                               const char *version, const char *detail) {
  boolean         is_later = c_proposal_position_get(proposal, first) > c_proposal_position_get(proposal, second);
  CProposalReason reason;
  ConcordiaIssue *issue;

  reason = c_proposal_reason_create(proposal, CIK_INCOMPATIBLE, is_later ? first : second, is_later ? second : first, detail);
  issue  = (ConcordiaIssue *)nexus_data_list_at(reason.issues, 0U);

  issue->incompatibility         = incompatibility;
  issue->incompatibility_version = version;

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
  const char      *first      = nexus_json_member_text_get(parties->items[0], C_MEMBER_ID);
  const char      *second     = NULL;

  NexusSemanticVersion version;
  NexusSemanticVersion other_version;
  OrdoItems           *when;
  NexusDataList       *any;
  uint32               i;
  uint32               at;

  if (!nexus_strings_string_equals(nexus_json_member_text_get(record, C_MEMBER_SEVERITY), C_SEVERITY_BREAKS)) {
    return;
  }

  any = c_proposal_set_create(proposal);

  /* Raw array: one set for the declarer and each party, as Ordo takes them. */
  when    = (OrdoItems *)nexus_data_arena_allocate(proposal->scratch, (uint_large)(parties->count + 1U) * NEXUS_SIZEOF(*when));
  when[0] = c_proposal_one(proposal, declarer);

  for (i = 0U; i < parties->count; i++) {
    const char    *party    = nexus_json_member_text_get(parties->items[i], C_MEMBER_ID);
    const char    *range    = nexus_json_member_text_get(parties->items[i], C_MEMBER_VERSION);
    NexusDataList *versions = c_proposal_set_create(proposal);

    for (at = c_proposal_item_find(proposal, party); c_proposal_item_check(proposal, at, party); at++) {
      if (c_proposal_range_check(proposal, at, range)) {
        c_proposal_set_add(versions, at);
      }
    }

    when[i + 1U] = c_proposal_set_view(versions);

    if (!nexus_strings_string_equals(first, party)) {
      second = party;
    }
  }

  version = c_version_verified_parse(nexus_json_member_text_get(record, C_MEMBER_VERSION));

  if (c_proposal_ignore_add(proposal, any, COK_IGNORE_INCOMPATIBILITY, identifier, NULL, &version)) {
    return;
  }

  c_proposal_resolvers_add(proposal, any, identifier, &version);

  for (i = 0U; i < c_proposal_item_count(proposal); i++) {
    const NexusJson *entries = nexus_json_member_get(c_proposal_item_get(proposal, i)->package->manifest, C_MEMBER_INCOMPATIBILITIES);

    for (at = 0U; entries != NULL && at < entries->count; at++) {
      if (!nexus_strings_string_equals(nexus_json_member_text_get(entries->items[at], C_MEMBER_ID), identifier)) {
        continue;
      }

      other_version = c_version_verified_parse(nexus_json_member_text_get(entries->items[at], C_MEMBER_VERSION));

      if (other_version > version || (other_version == version && i < declarer)) {
        c_proposal_set_add(any, i);
      }
    }
  }

  (void)c_proposal_constraint_add(proposal, when, parties->count + 1U, any,
                                  c_proposal_clash_create(proposal, first, second, identifier, nexus_json_member_text_get(record, C_MEMBER_VERSION),
                                                          nexus_json_member_text_get(record, C_MEMBER_REASON)));
}

static void c_proposal_records_add(CProposal *proposal) {
  const NexusJson *entries;
  uint32           i;
  uint32           at;

  for (i = 0U; i < c_proposal_item_count(proposal); i++) {
    entries = nexus_json_member_get(c_proposal_item_get(proposal, i)->package->manifest, C_MEMBER_INCOMPATIBILITIES);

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
  const char    *name    = nexus_json_member_text_get(entry, C_MEMBER_NAME);
  const char    *package = c_proposal_item_get(proposal, item)->identifier;
  OrdoItems      when[2];
  NexusDataList *none = c_proposal_set_create(proposal);
  NexusDataList *lifting;
  NexusDataList *providers;
  uint32         i;

  when[0] = c_proposal_one(proposal, item);

  /* A package that provides the name of an installed package never loads with all that is enabled. */
  if (c_proposal_item_find(proposal, name) < c_proposal_item_count(proposal)) {
    const char *detail   = nexus_data_arena_string_format(proposal->arena, "%s is both a package and a provided name", name);
    uint32      position = c_proposal_position_get(proposal, name);
    boolean     is_later = position < c_proposal_wanted_count(proposal) && position > c_proposal_position_get(proposal, package);

    /* It is said of the one that a plan would leave out. */
    (void)c_proposal_constraint_add(proposal, when, 1U, none,
                                    is_later ? c_proposal_clash_create(proposal, package, name, NULL, NULL, detail)
                                             : c_proposal_reason_create(proposal, CIK_INCOMPATIBLE, package, name, detail));
  }

  if (!c_manifest_provision_is_exclusive(entry)) {
    return;
  }

  lifting = c_proposal_set_create(proposal);

  if (c_proposal_ignore_add(proposal, lifting, COK_IGNORE_INCOMPATIBILITY, name, NULL, NULL)) {
    return;
  }

  c_proposal_resolvers_add(proposal, lifting, name, NULL);
  providers = c_proposal_providers_collect(proposal, name);

  for (i = 0U; i < c_proposal_set_count(providers); i++) {
    uint32      provider = c_proposal_set_get(providers, i);
    const char *other    = c_proposal_item_get(proposal, provider)->identifier;
    boolean     is_also;

    is_also = c_manifest_provision_is_exclusive(c_manifest_provision_find(c_proposal_item_get(proposal, provider)->package, name));

    /* Of two exclusive providers, one rule is enough. */
    if (nexus_strings_string_equals(other, package) || (is_also && provider < item)) {
      continue;
    }

    when[1] = c_proposal_one(proposal, provider);
    (void)c_proposal_constraint_add(
        proposal, when, 2U, lifting,
        c_proposal_clash_create(proposal, package, other, name, NULL,
                                nexus_data_arena_string_format(proposal->arena, "only one package may provide %s", name)));
  }
}

/*
Summary: what one name of an item's "exclusive" rules out: with that item, two
  providers of it under different identifiers.
*/
static void c_proposal_declaration_add(CProposal *proposal, uint32 item, const char *name) {
  NexusDataList *lifting = c_proposal_set_create(proposal);
  NexusDataList *providers;
  OrdoItems      when[3];
  uint32         i;
  uint32         at;

  if (c_proposal_ignore_add(proposal, lifting, COK_IGNORE_INCOMPATIBILITY, name, NULL, NULL)) {
    return;
  }

  c_proposal_resolvers_add(proposal, lifting, name, NULL);
  providers = c_proposal_providers_collect(proposal, name);
  when[0]   = c_proposal_one(proposal, item);

  for (i = 0U; i < c_proposal_set_count(providers); i++) {
    for (at = i + 1U; at < c_proposal_set_count(providers); at++) {
      const char *first  = c_proposal_item_get(proposal, c_proposal_set_get(providers, i))->identifier;
      const char *second = c_proposal_item_get(proposal, c_proposal_set_get(providers, at))->identifier;

      if (nexus_strings_string_equals(first, second)) {
        continue;
      }

      when[1] = c_proposal_one(proposal, c_proposal_set_get(providers, i));
      when[2] = c_proposal_one(proposal, c_proposal_set_get(providers, at));
      (void)c_proposal_constraint_add(
          proposal, when, 3U, lifting,
          c_proposal_clash_create(proposal, first, second, name, NULL,
                                  nexus_data_arena_string_format(proposal->arena, "only one package may provide %s", name)));
    }
  }
}

static void c_proposal_provisions_add(CProposal *proposal) {
  const NexusJson *entries;
  uint32           i;
  uint32           at;

  for (i = 0U; i < c_proposal_item_count(proposal); i++) {
    entries = nexus_json_member_get(c_proposal_item_get(proposal, i)->package->manifest, C_MEMBER_PROVIDES);

    for (at = 0U; entries != NULL && at < entries->count; at++) {
      c_proposal_provision_add(proposal, i, entries->items[at]);
    }

    entries = nexus_json_member_get(c_proposal_item_get(proposal, i)->package->manifest, C_MEMBER_EXCLUSIVE);

    for (at = 0U; entries != NULL && at < entries->count; at++) {
      c_proposal_declaration_add(proposal, i, entries->items[at]->text);
    }
  }
}

static void c_proposal_requirements_add(CProposal *proposal) {
  const NexusJson *entries;
  uint32           i;
  uint32           at;

  for (i = 0U; i < c_proposal_item_count(proposal); i++) {
    entries = nexus_json_member_get(c_proposal_item_get(proposal, i)->package->manifest, C_MEMBER_REQUIRES);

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

  for (i = 0U; i < c_proposal_ignore_count(proposal); i++) {
    c_proposal_wish_add(proposal, OWK_UNCHOSEN, c_proposal_item_count(proposal) + i);
  }

  for (i = 0U; i < c_proposal_wanted_count(proposal); i++) {
    const ConcordiaReference *reference = c_proposal_wanted_get(proposal, i);

    for (at = c_proposal_item_find(proposal, reference->identifier); c_proposal_item_check(proposal, at, reference->identifier); at++) {
      if (reference->version != NULL &&
          nexus_strings_string_equals(c_proposal_version_get(c_proposal_item_get(proposal, at)->package), reference->version)) {
        c_proposal_wish_add(proposal, OWK_CHOSEN, at);
      }
    }
  }

  for (i = 0U; i < proposal->profile->override_count; i++) {
    const ConcordiaOverride *override = &proposal->profile->overrides[i];

    if (override->kind != COK_CHOOSE_PROVIDER || override->other == NULL) {
      continue;
    }

    for (at = 0U; at < c_proposal_item_count(proposal); at++) {
      const char *identifier = c_proposal_item_get(proposal, at)->identifier;

      if (c_manifest_provision_find(c_proposal_item_get(proposal, at)->package, override->subject) != NULL &&
          !nexus_strings_string_equals(identifier, override->other) &&
          c_proposal_position_get(proposal, identifier) == c_proposal_wanted_count(proposal)) {
        c_proposal_wish_add(proposal, OWK_UNCHOSEN, at);
      }
    }
  }

  for (first = 0U; first < c_proposal_item_count(proposal); first = end) {
    for (end = first + 1U;; end++) {
      if (!c_proposal_item_check(proposal, end, c_proposal_item_get(proposal, first)->identifier)) {
        break;
      }
    }

    for (at = end; at > first + 1U; at--) {
      c_proposal_wish_add(proposal, OWK_UNCHOSEN, at - 1U);
    }
  }
}

static void c_proposal_change_add(CProposal *proposal, ConcordiaChangeKind kind, const char *subject, const char *before, const char *after) {
  ConcordiaChange change;

  change.kind          = kind;
  change.override_kind = COK_IGNORE_INCOMPATIBILITY;
  change.subject       = subject;
  change.from          = before;
  change.to            = after;
  (void)nexus_data_list_append(proposal->changes, &change);
}

/*
Summary: the one chosen item that provides name, or the item count when there is
  none or several.
*/
static uint32 c_proposal_supplier_find(const CProposal *proposal, const char *name, const boolean *chosen) {
  uint32 supplier = c_proposal_item_count(proposal);
  uint32 i;

  for (i = 0U; i < c_proposal_item_count(proposal); i++) {
    if (chosen[i] && c_manifest_provision_find(c_proposal_item_get(proposal, i)->package, name) != NULL) {
      if (supplier < c_proposal_item_count(proposal)) {
        return c_proposal_item_count(proposal);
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

  for (i = 0U; i < c_proposal_item_count(proposal); i++) {
    if (c_manifest_provision_find(c_proposal_item_get(proposal, i)->package, name) == NULL) {
      continue;
    }

    if (first != NULL && !nexus_strings_string_equals(first, c_proposal_item_get(proposal, i)->identifier)) {
      return TRUE;
    }

    first = c_proposal_item_get(proposal, i)->identifier;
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
  ConcordiaOverride override;
  boolean           is_exclusive;
  boolean           is_settled;
  uint32            i;

  if (supplier == c_proposal_item_count(proposal)) {
    return;
  }

  is_exclusive = c_manifest_provision_is_exclusive(c_manifest_provision_find(c_proposal_item_get(proposal, supplier)->package, name));

  for (i = 0U; !is_exclusive && i < c_proposal_item_count(proposal); i++) {
    is_exclusive = chosen[i] && c_manifest_exclusive_check(c_proposal_item_get(proposal, i)->package, name);
  }

  if (!is_exclusive) {
    return;
  }

  for (i = 0U; i < profile->override_count; i++) {
    if (profile->overrides[i].kind == COK_CHOOSE_PROVIDER && nexus_strings_string_equals(profile->overrides[i].subject, name)) {
      before = profile->overrides[i].other;
      break;
    }
  }

  if (before != NULL) {
    /* The choice the profile made holds already. */
    is_settled = nexus_strings_string_equals(before, c_proposal_item_get(proposal, supplier)->identifier);
  } else {
    /* There is none to record for a provider that is enabled already, or that has no rival. */
    is_settled = c_proposal_position_get(proposal, c_proposal_item_get(proposal, supplier)->identifier) < c_proposal_wanted_count(proposal) ||
                 !c_proposal_rival_check(proposal, name);
  }

  if (is_settled) {
    return;
  }

  override.kind    = COK_CHOOSE_PROVIDER;
  override.subject = name;

  /* From the last, so that a removal moves none that is still to be looked at. */
  for (i = profile->override_count; i > 0U; i--) {
    if (profile->overrides[i - 1U].kind == COK_CHOOSE_PROVIDER && nexus_strings_string_equals(profile->overrides[i - 1U].subject, name)) {
      override.other = profile->overrides[i - 1U].other;
      concordia_profile_override_remove(proposal->arena, profile, &override);
    }
  }

  override.other = c_proposal_item_get(proposal, supplier)->identifier;
  concordia_profile_override_add(proposal->arena, profile, &override);
  c_proposal_change_add(proposal, CCK_PROVIDER, name, before, override.other);
}

/* Summary: the chosen item of identifier, or the item count. */
static uint32 c_proposal_chosen_find(const CProposal *proposal, const char *identifier, const boolean *chosen) {
  uint32 i;

  for (i = c_proposal_item_find(proposal, identifier); c_proposal_item_check(proposal, i, identifier); i++) {
    if (chosen[i]) {
      return i;
    }
  }

  return c_proposal_item_count(proposal);
}

/* Summary: the profile a selection stands for, and how it differs from the given one. */
static ConcordiaProfile c_proposal_profile_create(CProposal *proposal, const boolean *chosen) {
  ConcordiaProfile profile;
  uint32           i;
  uint32           at;

  nexus_memory_bytes_clear(&profile, NEXUS_SIZEOF(profile));
  profile.name      = proposal->profile->name;
  proposal->changes = nexus_data_list_create_in_arena(proposal->arena, NEXUS_SIZEOF(ConcordiaChange), 0U);

  for (i = 0U; i < c_proposal_wanted_count(proposal); i++) {
    const ConcordiaReference *reference = c_proposal_wanted_get(proposal, i);
    const char               *before    = reference->version;
    const char               *version;
    uint32                    newest;

    newest = c_proposal_item_find(proposal, reference->identifier);

    at = c_proposal_chosen_find(proposal, reference->identifier, chosen);

    if (before == NULL && newest < c_proposal_item_count(proposal)) {
      before = c_proposal_version_get(c_proposal_item_get(proposal, newest)->package);
    }

    if (at == c_proposal_item_count(proposal)) {
      c_proposal_change_add(proposal, CCK_DISABLE, reference->identifier, before, NULL);
      continue;
    }

    version = c_proposal_version_get(c_proposal_item_get(proposal, at)->package);

    if (nexus_strings_string_equals(before, version)) {
      concordia_profile_enable(proposal->arena, &profile, reference->identifier, reference->version);
    } else {
      concordia_profile_enable(proposal->arena, &profile, reference->identifier, version);
      c_proposal_change_add(proposal, CCK_VERSION, reference->identifier, before, version);
    }
  }

  for (i = 0U; i < c_proposal_item_count(proposal); i++) {
    const char *identifier = c_proposal_item_get(proposal, i)->identifier;
    const char *version    = c_proposal_version_get(c_proposal_item_get(proposal, i)->package);

    if (!chosen[i]) {
      continue;
    }

    if (c_proposal_position_get(proposal, identifier) == c_proposal_wanted_count(proposal)) {
      concordia_profile_enable(proposal->arena, &profile, identifier, i == c_proposal_item_find(proposal, identifier) ? NULL : version);
      c_proposal_change_add(proposal, CCK_ENABLE, identifier, NULL, version);
    }
  }

  for (i = 0U; i < proposal->profile->override_count; i++) {
    concordia_profile_override_add(proposal->arena, &profile, &proposal->profile->overrides[i]);
  }

  /* One change for each name, at the first chosen package that requires it. */
  for (i = 0U; i < c_proposal_item_count(proposal); i++) {
    const NexusJson *entries = nexus_json_member_get(c_proposal_item_get(proposal, i)->package->manifest, C_MEMBER_REQUIRES);

    for (at = 0U; chosen[i] && entries != NULL && at < entries->count; at++) {
      const char *named = nexus_json_member_text_get(entries->items[at], C_MEMBER_ID);
      uint32      seen;

      for (seen = 0U; seen < nexus_data_list_length_get(proposal->changes); seen++) {
        const ConcordiaChange *change = (const ConcordiaChange *)nexus_data_list_at_const(proposal->changes, seen);

        if (change->kind == CCK_PROVIDER && nexus_strings_string_equals(change->subject, named)) {
          break;
        }
      }

      if (seen == nexus_data_list_length_get(proposal->changes)) {
        c_proposal_provider_choose(proposal, &profile, named, chosen);
      }
    }
  }

  for (i = 0U; i < c_proposal_ignore_count(proposal); i++) {
    if (chosen[c_proposal_item_count(proposal) + i]) {
      const ConcordiaOverride *ignore = c_proposal_ignore_get(proposal, i);
      ConcordiaChange         *added;

      concordia_profile_override_add(proposal->arena, &profile, ignore);
      c_proposal_change_add(proposal, CCK_OVERRIDE, ignore->subject, NULL, ignore->other);
      added = (ConcordiaChange *)nexus_data_list_at(proposal->changes, nexus_data_list_length_get(proposal->changes) - 1U);

      added->override_kind = ignore->kind;
    }
  }

  return profile;
}

static void c_proposal_issue_add(CProposal *proposal, const ConcordiaIssue *issue) {
  (void)nexus_data_list_append(proposal->issues, issue);
}

/* Summary: adds an issue that is not said yet: two versions of a package can break one rule. */
static void c_proposal_issue_add_once(CProposal *proposal, const ConcordiaIssue *issue) {
  uint_large i;

  for (i = 0U; i < nexus_data_list_length_get(proposal->issues); i++) {
    const ConcordiaIssue *held = (const ConcordiaIssue *)nexus_data_list_at_const(proposal->issues, i);

    if (held->kind == issue->kind && nexus_strings_string_equals_nullable(held->package, issue->package) &&
        nexus_strings_string_equals_nullable(held->other, issue->other) &&
        nexus_strings_string_equals_nullable(held->incompatibility, issue->incompatibility) &&
        nexus_strings_string_equals_nullable(held->detail, issue->detail)) {
      return;
    }
  }

  c_proposal_issue_add(proposal, issue);
}

/* Summary: why nothing can be chosen, in package terms. */
static void c_proposal_conflict_report(CProposal *proposal, const OrdoProblem *problem, const OrdoSolution *solution, uint64 step_limit) {
  OrdoConflict conflict;
  uint_large   first;
  uint32       turn;
  uint32       i;
  uint_large   at;

  conflict = ordo_conflict_compute(proposal->scratch, problem, solution, ORDO_INDEX_NONE, step_limit);
  first    = nexus_data_list_length_get(proposal->issues);

  /* The faults; with none, what is asked for and cannot all be had. */
  for (turn = 0U; turn < 2U && nexus_data_list_length_get(proposal->issues) == first; turn++) {
    for (i = 0U; i < conflict.constraint_count; i++) {
      const CProposalReason *reason = (const CProposalReason *)nexus_data_list_at_const(proposal->reasons, conflict.constraints[i]);

      if (reason->issues == NULL || reason->is_premise != (turn == 1U)) {
        continue;
      }

      for (at = 0U; at < nexus_data_list_length_get(reason->issues); at++) {
        c_proposal_issue_add_once(proposal, (const ConcordiaIssue *)nexus_data_list_at_const(reason->issues, at));
      }
    }
  }
}

/*
Summary: TRUE when the profile forces the item of later after the one of
  earlier, so that a requirement of later by earlier orders nothing.
*/
static boolean c_proposal_forced_check(const CProposal *proposal, uint32 later, uint32 earlier) {
  return later != earlier && c_profile_override_check(proposal->profile, COK_ORDER_AFTER, c_proposal_item_get(proposal, later)->identifier,
                                                      c_proposal_item_get(proposal, earlier)->identifier);
}

/*
Summary: what an item must follow that is left out too: a package it requires,
  else every chosen provider of a name it requires, else a package it is forced
  after. None when nothing left out is ordered before it. For a name, out_name is
  it.
*/
static NexusDataList *c_proposal_blockers_collect(CProposal *proposal, uint32 item, const boolean *chosen, const boolean *is_left_out,
                                                  const char **out_name) {
  const NexusJson *entries  = nexus_json_member_get(c_proposal_item_get(proposal, item)->package->manifest, C_MEMBER_REQUIRES);
  NexusDataList   *blockers = c_proposal_set_create(proposal);
  uint32           i;
  uint32           at;

  *out_name = NULL;

  for (i = 0U; entries != NULL && i < entries->count; i++) {
    const char *named  = nexus_json_member_text_get(entries->items[i], C_MEMBER_ID);
    uint32      target = c_proposal_chosen_find(proposal, named, chosen);
    boolean     is_held;
    boolean     is_ordered;

    if (target < c_proposal_item_count(proposal)) {
      if (is_left_out[target] && !c_proposal_forced_check(proposal, target, item)) {
        c_proposal_set_add(blockers, target);

        return blockers;
      }

      continue;
    }

    /* What it provides itself holds it back from nothing. */
    if (c_manifest_provision_find(c_proposal_item_get(proposal, item)->package, named) != NULL) {
      continue;
    }

    is_held    = TRUE;
    is_ordered = FALSE;

    for (at = 0U; at < c_proposal_item_count(proposal); at++) {
      if (chosen[at] && c_manifest_provision_find(c_proposal_item_get(proposal, at)->package, named) != NULL) {
        is_held    = is_held && is_left_out[at];
        is_ordered = is_ordered || !c_proposal_forced_check(proposal, at, item);
        c_proposal_set_add(blockers, at);
      }
    }

    if (is_held && is_ordered) {
      *out_name = named;

      return blockers;
    }

    nexus_data_list_clear(blockers);
  }

  for (i = 0U; i < proposal->profile->override_count; i++) {
    const ConcordiaOverride *override = &proposal->profile->overrides[i];

    if (override->kind != COK_ORDER_AFTER || override->other == NULL ||
        !nexus_strings_string_equals(override->subject, c_proposal_item_get(proposal, item)->identifier)) {
      continue;
    }

    at = c_proposal_chosen_find(proposal, override->other, chosen);

    if (at < c_proposal_item_count(proposal) && is_left_out[at]) {
      c_proposal_set_add(blockers, at);

      break;
    }
  }

  return blockers;
}

/*
Summary: leaves in is_left_out only the items that must follow another of those
  left in. FALSE when none is left: no cycle holds anything back.
*/
static boolean c_proposal_stuck_keep(CProposal *proposal, const boolean *chosen, boolean *is_left_out) {
  const char *name;
  boolean     is_pruned;
  boolean     is_any = FALSE;
  uint32      i;

  for (;;) {
    is_pruned = FALSE;

    for (i = 0U; i < c_proposal_item_count(proposal); i++) {
      if (is_left_out[i] && c_proposal_set_count(c_proposal_blockers_collect(proposal, i, chosen, is_left_out, &name)) == 0U) {
        is_left_out[i] = FALSE;
        is_pruned      = TRUE;
      }
    }

    if (!is_pruned) {
      break;
    }
  }

  for (i = 0U; i < c_proposal_item_count(proposal); i++) {
    is_any = is_any || is_left_out[i];
  }

  return is_any;
}

/*
Summary: a set of items each of which must follow another of the set, so that
  none can be first: a cycle among the stuck ones, and all that its members must
  follow. way_out gets the unchosen packages that would meet a name one of them
  is held by.
*/
static void c_proposal_cycle_collect(CProposal *proposal, const boolean *chosen, const boolean *is_stuck, boolean *is_member,
                                     NexusDataList *way_out) {
  NexusDataList *members = c_proposal_set_create(proposal);
  NexusDataList *blockers;
  const char    *name;
  uint32         item;
  uint32         i;
  uint32         at;

  for (item = 0U; item < c_proposal_item_count(proposal); item++) {
    if (is_stuck[item]) {
      break;
    }
  }

  /* The walk marks what it passes; the first item it meets again is on a cycle. */
  for (;;) {
    if (is_member[item]) {
      break;
    }

    is_member[item] = TRUE;
    item            = c_proposal_set_get(c_proposal_blockers_collect(proposal, item, chosen, is_stuck, &name), 0U);
  }

  nexus_memory_bytes_clear(is_member, (uint_large)c_proposal_item_count(proposal) * NEXUS_SIZEOF(*is_member));
  is_member[item] = TRUE;
  c_proposal_set_add(members, item);

  for (i = 0U; i < c_proposal_set_count(members); i++) {
    blockers = c_proposal_blockers_collect(proposal, c_proposal_set_get(members, i), chosen, is_stuck, &name);

    for (at = 0U; at < c_proposal_set_count(blockers); at++) {
      uint32 blocker = c_proposal_set_get(blockers, at);

      if (!is_member[blocker]) {
        is_member[blocker] = TRUE;
        c_proposal_set_add(members, blocker);
      }
    }

    for (at = 0U; name != NULL && at < c_proposal_item_count(proposal); at++) {
      if (!chosen[at] &&
          (c_proposal_item_check(proposal, at, name) || c_manifest_provision_find(c_proposal_item_get(proposal, at)->package, name) != NULL)) {
        c_proposal_set_add(way_out, at);
      }
    }
  }
}

/*
Summary: rules out a selection that the plan leaves something out of. Ordo's
  solver ignores ordering, so this is a cycle: its members do not load together
  unless another package meets a name that holds one of them.
*/
static void c_proposal_selection_exclude(CProposal *proposal, const boolean *chosen, const ConcordiaPlan *plan) {
  CProposalReason reason;
  NexusDataList  *way_out = c_proposal_set_create(proposal);
  OrdoItems      *when;
  boolean        *is_left_out;
  boolean        *is_member;

  uint32 when_count = 0U;
  uint32 i;
  uint32 at;

  nexus_memory_bytes_clear(&reason, NEXUS_SIZEOF(reason));
  reason.issues = nexus_data_list_create_in_arena(proposal->arena, NEXUS_SIZEOF(ConcordiaIssue), 0U);

  /* Raw arrays: a flag for each item, and the sets of one constraint as Ordo takes them; all sized once. */
  when        = (OrdoItems *)nexus_data_arena_allocate(proposal->scratch, (uint_large)c_proposal_item_count(proposal) * NEXUS_SIZEOF(*when));
  is_left_out = (boolean *)nexus_data_arena_allocate(proposal->scratch, (uint_large)c_proposal_item_count(proposal) * NEXUS_SIZEOF(*is_left_out));
  is_member   = (boolean *)nexus_data_arena_allocate(proposal->scratch, (uint_large)c_proposal_item_count(proposal) * NEXUS_SIZEOF(*is_member));

  for (i = 0U; i < c_proposal_item_count(proposal); i++) {
    is_left_out[i] = chosen[i];

    for (at = 0U; at < plan->count; at++) {
      if (concordia_catalog_package_get(proposal->catalog, plan->order[at]) == c_proposal_item_get(proposal, i)->package) {
        is_left_out[i] = FALSE;
      }
    }
  }

  nexus_memory_bytes_clear(is_member, (uint_large)c_proposal_item_count(proposal) * NEXUS_SIZEOF(*is_member));

  if (c_proposal_stuck_keep(proposal, chosen, is_left_out)) {
    c_proposal_cycle_collect(proposal, chosen, is_left_out, is_member, way_out);
  } else {
    /* No cycle to name: only this very selection is ruled out. */

    for (i = 0U; i < c_proposal_item_count(proposal) + c_proposal_ignore_count(proposal); i++) {
      if (!chosen[i]) {
        c_proposal_set_add(way_out, i);
      }
    }

    nexus_memory_bytes_copy(chosen, is_member, (uint_large)c_proposal_item_count(proposal) * NEXUS_SIZEOF(*is_member));
  }

  for (i = 0U; i < plan->issues.count; i++) {
    const ConcordiaIssue *issue = &plan->issues.items[i];

    if (issue->kind == CIK_CYCLE && !issue->is_overridden) {
      at = c_proposal_chosen_find(proposal, issue->package, chosen);

      if (at < c_proposal_item_count(proposal) && is_member[at]) {
        (void)nexus_data_list_append(reason.issues, issue);
      }
    }
  }

  for (i = 0U; i < c_proposal_item_count(proposal); i++) {
    if (is_member[i]) {
      when[when_count++] = c_proposal_one(proposal, i);
    }
  }

  (void)c_proposal_constraint_add(proposal, when, when_count, way_out, reason);
}

const ConcordiaProposal *concordia_proposal_compute(NexusDataArena *arena, const ConcordiaCatalog *catalog, const ConcordiaProfile *profile,
                                                    const ConcordiaProposalOptions *options) {
  NexusDataArena       scratch;
  CProposal            proposal;
  OrdoProblem          problem;
  OrdoSolution         solution;
  const ConcordiaPlan *plan;
  ConcordiaProposal   *result;

  uint64 step_limit;
  uint64 used = 0U;
  uint32 i;

  NEXUS_PROGRAM_PRECONDITION(arena != NULL && catalog != NULL && profile != NULL, "concordia_proposal_compute: NULL argument");

  nexus_data_arena_initialize(&scratch);
  proposal.arena       = arena;
  proposal.scratch     = &scratch;
  proposal.catalog     = catalog;
  proposal.profile     = profile;
  proposal.allowed     = options == NULL ? 0U : options->allowed;
  proposal.items       = nexus_data_list_create_in_arena(&scratch, NEXUS_SIZEOF(CProposalItem), 0U);
  proposal.ignores     = nexus_data_list_create_in_arena(&scratch, NEXUS_SIZEOF(ConcordiaOverride), 0U);
  proposal.wanted      = nexus_data_list_create_in_arena(&scratch, NEXUS_SIZEOF(ConcordiaReference), 0U);
  proposal.constraints = nexus_data_list_create_in_arena(&scratch, NEXUS_SIZEOF(OrdoConstraint), 0U);
  proposal.reasons     = nexus_data_list_create_in_arena(&scratch, NEXUS_SIZEOF(CProposalReason), 0U);
  proposal.wishes      = nexus_data_list_create_in_arena(&scratch, NEXUS_SIZEOF(OrdoWish), 0U);
  proposal.changes     = nexus_data_list_create_in_arena(arena, NEXUS_SIZEOF(ConcordiaChange), 0U);
  proposal.issues      = nexus_data_list_create_in_arena(arena, NEXUS_SIZEOF(ConcordiaIssue), 0U);

  result = (ConcordiaProposal *)nexus_data_arena_allocate(arena, NEXUS_SIZEOF(*result));
  nexus_memory_bytes_clear(result, NEXUS_SIZEOF(*result));
  step_limit = options == NULL || options->step_limit == 0U ? ORDO_STEP_LIMIT_DEFAULT : options->step_limit;

  c_proposal_wanted_collect(&proposal);
  plan = concordia_plan_compute(arena, catalog, profile);

  if (plan->count == c_proposal_wanted_count(&proposal)) {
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

  for (;;) {
    ConcordiaProfile     candidate;
    const ConcordiaPlan *tried;

    if (used >= step_limit) {
      result->status = CPS_GAVE_UP;
      result->issues = plan->issues;
      break;
    }

    problem.item_count       = c_proposal_item_count(&proposal) + c_proposal_ignore_count(&proposal);
    problem.constraint_count = (uint32)nexus_data_list_length_get(proposal.constraints);
    problem.constraints      = (const OrdoConstraint *)nexus_data_list_data_get_const(proposal.constraints);
    problem.wish_count       = (uint32)nexus_data_list_length_get(proposal.wishes);
    problem.wishes           = (const OrdoWish *)nexus_data_list_data_get_const(proposal.wishes);
    solution                 = ordo_solution_compute(&scratch, &problem, step_limit - used);
    used += solution.steps;

    if (solution.status == OSS_IMPOSSIBLE) {
      result->status = CPS_IMPOSSIBLE;

      /* The catalog's issues lead a plan's: a rejected package says why a requirement is missing. */
      for (i = 0U; i < concordia_catalog_issues_get(catalog).count; i++) {
        c_proposal_issue_add(&proposal, &plan->issues.items[i]);
      }

      c_proposal_conflict_report(&proposal, &problem, &solution, step_limit);
      result->issues.items = (const ConcordiaIssue *)nexus_data_list_data_get_const(proposal.issues);
      result->issues.count = (uint32)nexus_data_list_length_get(proposal.issues);
      break;
    }

    /* An unfinished selection may let go of more than it has to, so it is not proposed. */
    if (solution.status != OSS_SOLVED) {
      result->status = CPS_GAVE_UP;
      result->issues = plan->issues;
      break;
    }

    candidate = c_proposal_profile_create(&proposal, solution.chosen);
    tried     = concordia_plan_compute(arena, catalog, &candidate);

    if (tried->count == candidate.enabled_count) {
      result->status       = CPS_PROPOSED;
      result->profile      = candidate;
      result->changes      = (const ConcordiaChange *)nexus_data_list_data_get_const(proposal.changes);
      result->change_count = (uint32)nexus_data_list_length_get(proposal.changes);
      result->issues       = tried->issues;
      break;
    }

    c_proposal_selection_exclude(&proposal, solution.chosen, tried);
    used++; /* the exclusion counts as a step, so that the limit ends the search */
  }

  nexus_data_arena_release(&scratch);

  return result;
}
